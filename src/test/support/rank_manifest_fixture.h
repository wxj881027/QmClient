#ifndef TEST_SUPPORT_RANK_MANIFEST_FIXTURE_H
#define TEST_SUPPORT_RANK_MANIFEST_FIXTURE_H

#include <game/client/components/qmclient/rank_demo_manifest.h>

#include <limits>
#include <string>
#include <vector>

namespace qmclient::test
{
	inline std::string JsonString(const std::string &Text)
	{
		std::string Out = "\"";
		for(const char Char : Text)
		{
			switch(Char)
			{
			case '"': Out += "\\\""; break;
			case '\\': Out += "\\\\"; break;
			case '\n': Out += "\\n"; break;
			case '\r': Out += "\\r"; break;
			case '\t': Out += "\\t"; break;
			default: Out += Char; break;
			}
		}
		Out += '\"';
		return Out;
	}

	inline std::string EntryLine(const qmclient::rank_demo::SEntry &Entry)
	{
		std::string Out = "{\"status\":\"ok\",\"map\":" + JsonString(Entry.m_Map) +
				  ",\"rank\":" + std::to_string(Entry.m_Rank) +
				  ",\"demo\":" + JsonString(Entry.m_Demo);
		if(!Entry.m_Time.empty())
			Out += ",\"time\":" + JsonString(Entry.m_Time);
		if(Entry.m_Cid != 0)
			Out += ",\"cid\":" + std::to_string(Entry.m_Cid);
		if(Entry.m_Ts != std::numeric_limits<int64_t>::min())
			Out += ",\"ts\":" + std::to_string(Entry.m_Ts);
		if(!Entry.m_Kind.empty())
			Out += ",\"kind\":" + JsonString(Entry.m_Kind);
		if(Entry.m_Team != 0)
			Out += ",\"team\":" + std::to_string(Entry.m_Team);
		if(!Entry.m_Uuid.empty())
			Out += ",\"uuid\":" + JsonString(Entry.m_Uuid);
		if(!Entry.m_Rev.empty())
			Out += ",\"rev\":" + JsonString(Entry.m_Rev);
		if(Entry.m_Kept)
			Out += ",\"kept\":true";
		if(!Entry.m_Names.empty())
		{
			Out += ",\"names\":[";
			size_t Start = 0;
			bool First = true;
			while(Start <= Entry.m_Names.size())
			{
				size_t End = Entry.m_Names.find(", ", Start);
				if(End == std::string::npos)
					End = Entry.m_Names.size();
				if(!First)
					Out += ',';
				First = false;
				Out += JsonString(Entry.m_Names.substr(Start, End - Start));
				if(End == Entry.m_Names.size())
					break;
				Start = End + 2;
			}
			Out += ']';
		}
		if(!Entry.m_vFinishers.empty())
		{
			Out += ",\"finishers\":[";
			for(size_t Index = 0; Index < Entry.m_vFinishers.size(); ++Index)
			{
				if(Index != 0)
					Out += ',';
				Out += std::to_string(Entry.m_vFinishers[Index]);
			}
			Out += ']';
		}
		if(Entry.m_HasGhosts)
		{
			Out += ",\"ghosts\":[";
			for(size_t Index = 0; Index < Entry.m_vGhosts.size(); ++Index)
			{
				if(Index != 0)
					Out += ',';
				Out += std::to_string(Entry.m_vGhosts[Index]);
			}
			Out += ']';
		}
		Out += "}";
		return Out;
	}

	inline bool ParseFixture(const std::vector<qmclient::rank_demo::SEntry> &vEntries, qmclient::rank_demo::CManifest &Out)
	{
		std::string Manifest;
		for(size_t Index = 0; Index < vEntries.size(); ++Index)
		{
			if(Index != 0)
				Manifest += "\n";
			Manifest += EntryLine(vEntries[Index]);
		}
		return Out.Parse(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size());
	}
} // namespace qmclient::test

#endif
