#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_USAGE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_USAGE_H

#include <base/io.h>
#include <base/str.h>

#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>

struct SQmChatCommandUsage
{
	unsigned m_UsageCount = 0;
	uint64_t m_LastUsedSeq = 0;
};

// 命令和行内表情各有独立的计数文件，复用容量限制、格式校验和原子保存。
class CQmChatUsage
{
	static constexpr size_t MAX_NAME = 128;
	static constexpr unsigned MAX_BYTES = 48 * 1024;
	std::map<std::string, SQmChatCommandUsage> m_Entries;
	uint64_t m_Seq = 0;
	uint64_t m_Revision = 0;

	static std::string Normalize(std::string_view Name)
	{
		if(Name.empty() || Name.size() > MAX_NAME)
			return {};
		for(unsigned char Ch : Name)
			if(Ch <= ' ' || Ch == 127 || Ch == '/')
				return {};
		std::string Text(Name);
		if(!str_utf8_check(Text.c_str()))
			return {};
		char aLower[MAX_NAME * 4 + 1];
		str_utf8_tolower(Text.c_str(), aLower, sizeof(aLower));
		return static_cast<size_t>(str_length(aLower)) <= MAX_NAME ? std::string(aLower) : std::string();
	}

public:
	static constexpr size_t CAPACITY = 256;
	uint64_t Revision() const { return m_Revision; }

	SQmChatCommandUsage Lookup(std::string_view Name) const
	{
		const auto It = m_Entries.find(Normalize(Name));
		return It == m_Entries.end() ? SQmChatCommandUsage{} : It->second;
	}

	bool RecordKey(std::string_view Key)
	{
		const std::string Name = Normalize(Key);
		if(Name.empty())
			return false;
		if(m_Entries.size() == CAPACITY && !m_Entries.contains(Name))
		{
			const auto Victim = std::min_element(m_Entries.begin(), m_Entries.end(), [](const auto &A, const auto &B) {
				return std::tie(A.second.m_UsageCount, A.second.m_LastUsedSeq) < std::tie(B.second.m_UsageCount, B.second.m_LastUsedSeq);
			});
			m_Entries.erase(Victim);
		}
		auto &Entry = m_Entries[Name];
		if(Entry.m_UsageCount < std::numeric_limits<unsigned>::max())
			++Entry.m_UsageCount;
		Entry.m_LastUsedSeq = ++m_Seq;
		++m_Revision;
		return true;
	}

	std::string Serialize() const
	{
		std::string Result = "QmChatUsage1\n";
		for(const auto &[Name, Entry] : m_Entries)
			Result += Name + "\t" + std::to_string(Entry.m_UsageCount) + "\t" + std::to_string(Entry.m_LastUsedSeq) + "\n";
		return Result + "end\n";
	}

	bool Restore(std::string_view Data)
	{
		constexpr std::string_view Header = "QmChatUsage1\n";
		if(Data.size() > MAX_BYTES || !Data.starts_with(Header) || !Data.ends_with("end\n"))
			return false;
		Data.remove_prefix(Header.size());
		Data.remove_suffix(4);
		decltype(m_Entries) Entries;
		uint64_t Seq = 0;
		while(!Data.empty())
		{
			const size_t End = Data.find('\n');
			if(End == std::string_view::npos || Entries.size() == CAPACITY)
				return false;
			const auto Row = Data.substr(0, End);
			Data.remove_prefix(End + 1);
			const size_t First = Row.find('\t');
			const size_t Second = Row.find('\t', First + 1);
			if(First == std::string_view::npos || Second == std::string_view::npos)
				return false;
			const std::string Name = Normalize(Row.substr(0, First));
			SQmChatCommandUsage Entry;
			const auto Parse = [](std::string_view Field, auto &Value) {
				auto [pEnd, Error] = std::from_chars(Field.data(), Field.data() + Field.size(), Value);
				return Error == std::errc{} && pEnd == Field.data() + Field.size() && Value != 0;
			};
			if(Name.empty() || !Parse(Row.substr(First + 1, Second - First - 1), Entry.m_UsageCount) ||
				!Parse(Row.substr(Second + 1), Entry.m_LastUsedSeq) || Entry.m_LastUsedSeq >= UINT64_MAX / 2 ||
				!Entries.emplace(Name, Entry).second)
				return false;
			Seq = std::max(Seq, Entry.m_LastUsedSeq);
		}
		m_Entries.swap(Entries);
		m_Seq = Seq;
		++m_Revision;
		return true;
	}

	void Load(IStorage &Storage, const char *pFilename)
	{
		void *pData = nullptr;
		unsigned Size = 0;
		if(Storage.ReadFileCheckedBounded(pFilename, IStorage::TYPE_SAVE, &pData, &Size, MAX_BYTES) == IStorage::EReadFileResult::SUCCESS)
		{
			std::unique_ptr<void, decltype(&std::free)> Data(pData, std::free);
			Restore(std::string_view(static_cast<const char *>(pData), Size));
		}
	}

	bool Save(IStorage &Storage, const char *pFilename) const
	{
		const auto Data = Serialize();
		qm_storage::EnsureFolder(&Storage, qm_storage::STATE_DIR);
		char aTemp[IO_MAX_PATH_LENGTH];
		IStorage::FormatTmpPath(aTemp, sizeof(aTemp), pFilename);
		IOHANDLE File = Storage.OpenFile(aTemp, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const bool Written = io_write(File, Data.data(), static_cast<unsigned>(Data.size())) == Data.size() && io_sync(File) == 0 && io_error(File) == 0;
		const bool Closed = io_close(File) == 0;
		if(Written && Closed && Storage.RenameFile(aTemp, pFilename, IStorage::TYPE_SAVE, false))
			return true;
		Storage.RemoveFile(aTemp, IStorage::TYPE_SAVE);
		return false;
	}
};

class CQmChatCommandUsage : public CQmChatUsage
{
	static constexpr const char *FILENAME = "qmclient/state/chat_command_usage.txt";

public:
	bool Record(const char *pLine)
	{
		if(!pLine || *pLine != '/')
			return false;
		const std::string_view Token(pLine + 1);
		return RecordKey(Token.substr(0, Token.find_first_of(" \t\r\n")));
	}

	void Load(IStorage &Storage) { CQmChatUsage::Load(Storage, FILENAME); }
	bool Save(IStorage &Storage) const { return CQmChatUsage::Save(Storage, FILENAME); }
};

#endif
