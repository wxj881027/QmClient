/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_CLIENT_FRIENDS_H
#define ENGINE_CLIENT_FRIENDS_H

#include <engine/console.h>
#include <engine/friends.h>

#include <array>

class IConfigManager;

class CFriends : public IFriends
{
	CFriendInfo m_aFriends[MAX_FRIENDS];
	char m_aaCategories[MAX_FRIEND_CATEGORIES][MAX_FRIEND_CATEGORY_LENGTH];
	int m_Foes;
	int m_NumFriends;
	int m_NumCategories;
	uint64_t m_Revision = 0;

	// 只保存下标加一，零为空。即使满员也至少有一半空槽，查询、增删和整表替换不再申请存储。
	static_assert(MAX_FRIENDS <= UINT16_MAX);
	std::array<uint16_t, MAX_FRIENDS * 2> m_aIdentitySlots{};
	bool m_HasClans = false;
	void IndexFriend(int Index);
	void RebuildIndex();

	static void ConAddFriend(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveFriend(IConsole::IResult *pResult, void *pUserData);
	static void ConAddFriendCategory(IConsole::IResult *pResult, void *pUserData);
	static void ConMoveFriendCategory(IConsole::IResult *pResult, void *pUserData);
	static void ConRenameFriendCategory(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveFriendCategory(IConsole::IResult *pResult, void *pUserData);
	static void ConSetFriendCategory(IConsole::IResult *pResult, void *pUserData);
	static void ConSetFriendPinned(IConsole::IResult *pResult, void *pUserData);
	static void ConSetFriendNote(IConsole::IResult *pResult, void *pUserData);
	static void ConClearFriendNote(IConsole::IResult *pResult, void *pUserData);
	static void ConFriends(IConsole::IResult *pResult, void *pUserData);

	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);

	static bool NormalizeCategoryName(const char *pCategory, char (&aCategory)[MAX_FRIEND_CATEGORY_LENGTH]);
	static bool IsClanMembersCategory(const char *pCategory);
	static bool IsProtectedCategory(const char *pCategory);
	int FindFriend(const char *pName, const char *pClan) const;

public:
	CFriends();

	void Init(bool Foes = false) override;
	bool ReplaceAll(const CFriendList &List) override;

	int NumFriends() const override { return m_NumFriends; }
	uint64_t Revision() const override { return m_Revision; }
	const CFriendInfo *GetFriend(int Index) const override;
	SIdentity MatchIdentity(const char *pName, const char *pClan, bool IgnoreClan) const override;
	int GetFriendState(const char *pName, const char *pClan) const override;
	bool IsFriend(const char *pName, const char *pClan, bool PlayersOnly) const override;
	bool IsFriendPinned(const char *pName, const char *pClan) const override;
	bool SetFriendPinned(const char *pName, const char *pClan, bool Pinned) override;
	const char *GetFriendCategory(const char *pName, const char *pClan) const override;
	const char *GetFriendNote(const char *pName, const char *pClan) const override;
	bool SetFriendNote(const char *pName, const char *pClan, const char *pNote) override;
	bool ClearFriendNote(const char *pName, const char *pClan) override;

	const char *DefaultCategory() const override { return IFriends::DEFAULT_CATEGORY; }
	int NumCategories() const override { return m_NumCategories; }
	const char *GetCategory(int Index) const override;
	int FindCategory(const char *pCategory) const override;
	bool AddCategory(const char *pCategory) override;
	bool MoveCategory(int FromIndex, int ToIndex) override;
	bool RenameCategory(const char *pOldCategory, const char *pNewCategory) override;
	bool RemoveCategory(const char *pCategory) override;
	bool SetFriendCategory(const char *pName, const char *pClan, const char *pCategory) override;

	void AddFriend(const char *pName, const char *pClan, const char *pCategory = nullptr) override;
	void RemoveFriend(const char *pName, const char *pClan) override;
	void RemoveFriend(int Index);
	void Friends();
};

#endif
