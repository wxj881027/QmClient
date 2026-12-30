#include <base/system.h>

#include <engine/external/unordered_dense/ankerl/unordered_dense.h>
#include <engine/keys.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_workshop.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace
{
	struct SBindCardText
	{
		const char *m_pId;
		const char *m_pTitle;
		const char *m_pDescription;
	};
#include "bind_workshop_site_text.inc"

	std::string Lower(std::string_view Text)
	{
		std::string Result(Text);
		std::transform(Result.begin(), Result.end(), Result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return Result;
	}

	bool Contains(std::string_view Haystack, std::string_view Needle)
	{
		if(Needle.empty())
			return true;
		if(Haystack.size() < Needle.size())
			return false;
		return Lower(Haystack).find(Lower(Needle)) != std::string::npos;
	}

	int CountNesting(std::string_view Command)
	{
		// 只有「bind 内再 bind」会加深控制台的嵌套层数；其它命令同帧执行。
		int Count = 0;
		const std::string Lowered = Lower(Command);
		size_t Pos = 0;
		while((Pos = Lowered.find("bind ", Pos)) != std::string::npos)
		{
			++Count;
			Pos += 5;
		}
		return Count;
	}

	std::vector<qm_bind_workshop::SPreset> MakeBuiltinPresets()
	{
		using qm_bind_workshop::EBindGrouping;
		using qm_bind_workshop::ECategory;
		using qm_bind_workshop::ESource;
		using qm_bind_workshop::SPreset;
		using qm_bind_workshop::SVariant;

		std::vector<SPreset> vPresets;
		vPresets.reserve(58);
		// 命令原文逐字符照抄社区公开写法；标题与说明是自写文案，全部走 Localize。
		// pSlot 直接给槽位，带修饰键的推荐键（ctrl+z、alt+s）因此和普通键落在同一套类型里。
		// RequiresCfg 为真表示命令只是 exec 一个 cfg 包：没有随包分发的文件，
		// 写下去的 bind 就是死键，所以这类预设不进「应用」路径（见 MakePresetPlan）。
		const auto Add = [&](const char *pId, const char *pTitle, const char *pDescription, ECategory Category, const CBindSlot &Slot, bool RequiresCfg,
					 std::vector<SVariant> vVariants, std::vector<qm_bind_workshop::SPresetParam> vParams = {},
					 EBindGrouping Grouping = EBindGrouping::EXCLUSIVE, std::vector<CBindSlot> vVariantSlots = {}) {
			SPreset Preset;
			Preset.m_Id = pId;
			Preset.m_pTitle = pTitle;
			Preset.m_pDescription = pDescription;
			Preset.m_Category = Category;
			Preset.m_Source = ESource::BUILTIN;
			Preset.m_RequiresCfg = RequiresCfg;
			Preset.m_RecommendedSlot = Slot;
			Preset.m_Grouping = Grouping;
			Preset.m_vVariantSlots = std::move(vVariantSlots);
			Preset.m_vVariants = std::move(vVariants);
			Preset.m_vParams = std::move(vParams);
			vPresets.push_back(std::move(Preset));
		};

		Add("precision_jump", "精准跳", "起跳瞬间锁住鼠标距离，松开还原。", ECategory::MOVEMENT, CBindSlot(KEY_SPACE, KeyModifier::NONE), false,
			{{"Hold", "+jump; +toggle_restore cl_mouse_max_distance 2", {}}});
		// 左右方向键与 Y 都是原生绑定（旁观切换、队伍聊天），用 ALT 修饰避开抢占：
		// 按住 ALT 的组合键是独立槽位，不会顶掉玩家原有的方向键绑定。
		Add("three_tiles_jump", "三格水跳", "cfg 包：三格水提示与左右同跳。", ECategory::MOVEMENT, CBindSlot(KEY_RIGHT, 1 << KeyModifier::ALT), true,
			{{"Right", "+right; +jump", {}},
				{"Left", "+left; +jump", {}},
				{"Hint", "exec 三格水提示.cfg", {}},
				{"Chat", "say \"三格水? 太简单了吧!!! , 向右:.62 .63 .66 .81, 向左:.16 .31 .34\"", {}}},
			{}, EBindGrouping::ACTION_SET,
			{// 右跳/左跳各是一个方向键长按，提示与喊话是另外两件事：四个键都能同时存在。
				CBindSlot(KEY_RIGHT, 1 << KeyModifier::ALT), CBindSlot(KEY_LEFT, 1 << KeyModifier::ALT),
				CBindSlot(KEY_DOWN, KeyModifier::NONE), CBindSlot(KEY_Y, 1 << KeyModifier::ALT)});
		Add("delay_jump", "延时跳跃", "cfg 包：按坐标延时起跳。", ECategory::MOVEMENT, CBindSlot(KEY_W, 1 << KeyModifier::ALT), true,
			{{"On", "exec 延时跳跃_开.cfg", {}}});
		Add("dummy_hammer_hdf", "按住分身锤", "按住时左键开火附带分身锤。", ECategory::DUMMY, CBindSlot(KEY_MOUSE_1, KeyModifier::NONE), false,
			{{"Hold", "+toggle cl_dummy_hammer 1 0", {}}});
		Add("dummy_connect", "连接分身", "一键连接分身。", ECategory::DUMMY, CBindSlot(KEY_END, KeyModifier::NONE), false,
			{{"Connect", "dummy_connect", {}}});
		Add("dummy_switch", "切换分身切锤", "切换本体/分身，可选同时切锤。", ECategory::DUMMY, CBindSlot(KEY_X, KeyModifier::NONE), false,
			{{"Switch hammer", "toggle cl_dummy 0 1; +weapon1", {}},
				{"Plain", "toggle cl_dummy 0 1", {}}});
		Add("dummy_sync", "分身同步", "切锤并同步分身移动。", ECategory::DUMMY, CBindSlot(KEY_C, KeyModifier::NONE), false,
			{{"Sync", "+weapon1; toggle cl_dummy_copy_moves 0 1", {}}});
		Add("dummy_hook", "分身钩", "按住出分身钩，松开恢复。", ECategory::DUMMY, CBindSlot(KEY_H, KeyModifier::NONE), false,
			{{"Hold", "+toggle cl_dummy_control 1 0; +toggle cl_dummy_hook 1 0", {}},
				{"Sticky", "toggle cl_dummy_control 1 0; toggle cl_dummy_hook 1 0", {}}});
		Add("dummy_jump", "分身跳", "不切分身直接跳，按住生效。", ECategory::DUMMY, CBindSlot(KEY_M, KeyModifier::NONE), false,
			{{"Hold", "+toggle cl_dummy_control 1 0; +toggle cl_dummy_jump 1 0; +toggle cl_dummy_hammer 1 0", {}}});
		// 分身键位是「一组动作」：关分身 / 关本体 / 全关的用途各不相同，各占一个键。
		Add("dummy_keys", "分身键位", "关分身、关本体、全关三种重置。", ECategory::DUMMY, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Dummy only", "dummy_reset", {}},
				{"Both", "dummy_reset; toggle cl_dummy 0 1; dummy_reset; toggle cl_dummy 0 1", {}},
				{"Main only", "toggle cl_dummy 0 1; dummy_reset; toggle cl_dummy 0 1", {}}},
			{}, EBindGrouping::ACTION_SET,
			// K 在原生配置里是 kill：加 ALT 不要抢自杀键，L 与分号本来就空着。
			{CBindSlot(KEY_K, 1 << KeyModifier::ALT), CBindSlot(KEY_L, KeyModifier::NONE), CBindSlot(KEY_SEMICOLON, KeyModifier::NONE)});
		Add("keys_lock", "卡键", "cfg 包：开/关卡键与分身控制。", ECategory::DUMMY, CBindSlot(KEY_B, KeyModifier::NONE), true,
			{{"On", "exec 开启卡键.cfg", {}},
				{"Off", "exec 关闭卡键.cfg", {}},
				{"Reset both", "echo 卡键全关！; dummy_reset; toggle cl_dummy 0 1; dummy_reset; toggle cl_dummy 0 1", {}},
				{"Reset control", "echo 卡键全关！; +toggle cl_dummy_control 1 0; toggle cl_dummy 0 1; toggle cl_dummy 0 1", {}}});
		Add("auto_hammer", "自动换锤", "cfg 包：分身后自动切回锤子。", ECategory::DUMMY, CBindSlot(KEY_1, KeyModifier::NONE), true,
			{{"On", "exec 开启自动换锤.cfg", {}},
				{"Off", "exec 关闭自动换锤.cfg", {}}},
			{}, EBindGrouping::ACTION_SET,
			{CBindSlot(KEY_1, KeyModifier::NONE), CBindSlot(KEY_5, KeyModifier::NONE)});
		Add("dummy_control", "分身控制", "cfg 包：一键开关分身控制。", ECategory::DUMMY, CBindSlot(KEY_GRAVE, KeyModifier::NONE), true,
			{{"Toggle", "exec 开启分身控制.cfg", {}}});
		Add("df_mode", "DF 模式", "左键双锤、右键出钩。", ECategory::FLYING, CBindSlot(KEY_E, KeyModifier::NONE), false,
			{{"Mode", "echo DF 模式; bind mouse1 \"+fire; +toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook", {}}});
		Add("hdf_mode", "HDF 模式", "左键只出分身锤，右键出钩。", ECategory::FLYING, CBindSlot(KEY_R, KeyModifier::NONE), false,
			{{"Mode", "echo HDF 模式; bind mouse1 \"+toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook", {}}});
		Add("pf_mode", "PF 模式", "右键出钩带分身锤。", ECategory::FLYING, CBindSlot(KEY_O, KeyModifier::NONE), false,
			{{"Mode", "echo PF 模式; bind mouse1 \"+fire\"; bind mouse2 \"+hook; +toggle cl_dummy_hammer 1 0\"", {}}});
		Add("normal_mode", "正常模式", "还原左右键与自动锤。", ECategory::FLYING, CBindSlot(KEY_F, KeyModifier::NONE), false,
			{{"Mode", "echo 正常模式; bind mouse1 +fire; bind mouse2 +hook; cl_dummy_hammer 0", {}}});
		Add("three_fly", "三飞模式", "左键分身锤、右键出钩。", ECategory::FLYING, CBindSlot(KEY_Y, KeyModifier::NONE), false,
			{{"Mode", "echo 3Fly 模式; bind mouse2 \"+hook; cl_dummy_hammer 0\"; bind mouse1 \"+toggle cl_dummy_hammer 1 0\"", {}},
				{"Reset variant", "echo 3Fly 模式; bind mouse1 \"dummy_reset; cl_dummy_hammer 1; cl_dummy_copy_moves 0\"; bind mouse2 \"dummy_reset; +hook; cl_dummy_hammer 0; cl_dummy_copy_moves 1\"", {}},
				{"Sync", "echo 3Fly 模式; bind mouse2 \"+hook; cl_dummy_control 1; +toggle cl_dummy_hook 1 0; +toggle cl_dummy_copy_moves 1 0\"; bind mouse1 \"cl_dummy_control 0; +toggle cl_dummy_hammer 1 0\"", {}},
				{"Classic", "echo 3Fly 模式-df; bind mouse2 \"+hook; cl_dummy_control 1; +toggle cl_dummy_hook 1 0; +toggle cl_dummy_copy_moves 1 0\"; bind mouse1 \"cl_dummy_control 0; cl_dummy_copy_moves 0; +fire; +toggle cl_dummy_hammer 1 0\"; bind 切枪键 \"+prevweapon; +toggle cl_dummy_hammer 1 0\"", {}},
				{"Sticky", "echo 3Fly 模式-df-手动开同步; bind mouse2 \"+hook\"; bind mouse1 \"+fire; +toggle cl_dummy_hammer 1 0\"; bind 切枪键 \"+prevweapon; +toggle cl_dummy_hammer 1 0\"", {}}});
		Add("three_fly_hammer", "三飞分身锤", "侧键直接出分身锤。", ECategory::FLYING, CBindSlot(KEY_MOUSE_5, KeyModifier::NONE), false,
			{{"Dummy hammer", "+toggle cl_dummy_control 1 0; +toggle cl_dummy_fire 1 0", {}},
				{"With main fire", "+toggle cl_dummy_control 1 0; +toggle cl_dummy_fire 1 0; +fire", {}},
				{"Deep fly", "dummy_reset; cl_dummy_copy_moves 0; +weapon1; +fire; +toggle cl_dummy_hammer 1 0", {}}});
		Add("number_key_hdf_df", "数字键切换 hdf/df 模式", "数字键切锤并改写左键。", ECategory::FLYING, CBindSlot(KEY_1, KeyModifier::NONE), false,
			{{"Hammer", "+weapon1;+showhookcoll; bind 3 \"toggle cl_dummy 0 1\";bind mouse1 \"+toggle cl_dummy_hammer 1 0\"", {}},
				{"Pistol", "cl_dummy_restore_weapon 0;cl_dummy_copy_moves 0;+weapon2;bind mouse1 \"dummy_reset;+fire;+toggle cl_dummy_hammer 1 0\";bind 3 \"+weapon1;toggle cl_dummy 0 1;+weapon1;bind 3 \\\"toggle cl_dummy 0 1\\\";bind mouse1 \\\"+fire;+toggle cl_dummy_hammer 1 0\\\"\"", {}},
				{"Sync", "+weapon1;cl_dummy_restore_weapon 1;toggle cl_dummy_copy_moves 0 1;bind 3 \"toggle cl_dummy 0 1\";bind mouse1 \"+toggle cl_dummy_hammer 1 0\";bind 4 \"toggle cl_dummy_copy_moves 0 1\"", {}}});
		// HDF 切 DF 是「一组动作」：描述就写着两键互换，HDF 与 DF 各占一个键。
		Add("hdf_df_no_stuck", "HDF 切 DF 不卡锤", "两键互换 HDF/DF，不卡锤。", ECategory::FLYING, CBindSlot(KEY_R, KeyModifier::NONE), false,
			{{"HDF", "dummy_reset; cl_dummy_copy_moves 0; +nextweapon; +fire; bind mouse1 \"+weapon1; +toggle cl_dummy_hammer 1 0; bind mouse1 \\\"+toggle cl_dummy_hammer 1 0\\\"\"", {}},
				{"DF", "+weapon1; bind mouse1 \"+fire; +toggle cl_dummy_hammer 1 0\"", {}}},
			{}, EBindGrouping::ACTION_SET,
			{CBindSlot(KEY_R, KeyModifier::NONE), CBindSlot(KEY_E, KeyModifier::NONE)});
		Add("df_hdf_switch", "切飞不卡锤", "cfg 包：长按开火也不卡锤。", ECategory::FLYING, CBindSlot(KEY_E, KeyModifier::NONE), true,
			{{"No stuck", "exec 不卡锤_DF.cfg", {}},
				{"Classic", "exec DF.cfg", {}},
				{"Mode", "dummy_reset; cl_dummy_copy_moves 0; +weapon1; +fire; +toggle cl_dummy_hammer 1 0; bind mouse1 \"+toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook", {}}});
		Add("shitfly", "Shitfly 模式", "cfg 包：替代 PF 与 Hookfly。", ECategory::FLYING, CBindSlot(KEY_J, KeyModifier::NONE), true,
			{{"On", "exec Shitfly_模式_开.cfg", {}}});
		Add("hookfly", "Hookfly 模式", "cfg 包：卡键切分身后 HF。", ECategory::FLYING, CBindSlot(KEY_C, KeyModifier::NONE), true,
			{{"Body view", "exec hookfly_mode_on.cfg", {}},
				{"Main view", "exec Hookfly_模式_开.cfg", {}}});
		Add("kog_mode", "KOG 模式", "cfg 包：Kog 一键切换。", ECategory::FLYING, CBindSlot(KEY_K, KeyModifier::NONE), true,
			{{"On", "exec Kog_模式_开.cfg", {}}});
		// 侧键切枪是「一组动作」：后侧键上一把、前侧键下一把是两个独立动作，
		// 各自占一个键，一次应用要全绑上（二选一在这里没有意义）。
		Add("mouse_swift_weapons", "侧键切枪", "后侧键上一把，前侧键下一把。", ECategory::WEAPON, CBindSlot(KEY_MOUSE_4, KeyModifier::NONE), false,
			{{"Previous", "+prevweapon", {}},
				{"Next", "+nextweapon", {}}},
			{}, EBindGrouping::ACTION_SET,
			{CBindSlot(KEY_MOUSE_4, KeyModifier::NONE), CBindSlot(KEY_MOUSE_5, KeyModifier::NONE)});
		Add("quick_weapon", "按住切锤", "按住切到锤子，松开还原。", ECategory::WEAPON, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Hold", "+weapon1", {}}});
		Add("double_hammer_fire", "开火带分身锤", "左键开火同时按分身锤。", ECategory::WEAPON, CBindSlot(KEY_MOUSE_1, KeyModifier::NONE), false,
			{{"Hold", "+fire; +toggle cl_dummy_hammer 1 0", {}}});
		Add("gun_hammer_switch", "枪锤切换", "cfg 包：侧键只在枪与锤间切。", ECategory::WEAPON, CBindSlot(KEY_Z, KeyModifier::NONE), true,
			{{"On", "exec 开启枪锤切换.cfg", {}}});
		Add("weapon_master", "武器大师", "cfg 包：左键按顺序自动换枪。", ECategory::WEAPON, CBindSlot(KEY_6, KeyModifier::NONE), true,
			{{"On", "exec bind\\武器\\武器大师.txt", {}}});
		// 灵敏度这一族的目标值做成数值参数：默认取站点值，范围按 DDNet 配置项的实际
		// 取值区间夹紧（inp_mousesens 1..100000、cl_mouse_max_distance 0..5000，见
		// engine/shared/config_variables.h:480、122），这里只放出玩家真正会调的区间。
		Add("default_mouse_sense", "默认灵敏度", "设置灵敏度与鼠标范围，最小值归零。", ECategory::AIM, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Defaults", "inp_mousesens {sens}; cl_mouse_max_distance {dist}; cl_mouse_min_distance 0", {}}},
			{{"sens", "Sensitivity", 66, 1, 20000, 1}, {"dist", "Mouse distance", 350, 1, 1000, 10}});
		Add("low_sens_aim", "低灵敏度瞄准", "按住降灵敏度并显示辅助线。", ECategory::AIM, CBindSlot(KEY_S, KeyModifier::NONE), false,
			{{"Sensitivity only", "+showhookcoll; +toggle inp_mousesens 1 {sens}", {}},
				{"Full site set", "cl_show_hook_coll_own 2; +showhookcoll; +toggle inp_mousesens 1 {sens}; +toggle cl_mouse_max_distance 5000 {dist}", {}}},
			{{"sens", "Sensitivity", 66, 1, 20000, 1}, {"dist", "Mouse distance", 350, 1, 1000, 10}});
		Add("angle_45", "45 度角瞄准", "按住咬住 45 度角，松开还原。", ECategory::AIM, CBindSlot(KEY_SPACE, KeyModifier::NONE), false,
			{{"Hold", "+toggle cl_mouse_max_distance 2 {dist}; +toggle_restore inp_mousesens 1", {}}},
			{{"dist", "Mouse distance", 350, 1, 1000, 10}});
		Add("auto_3_grenade", "贴墙自动三炮", "按住贴墙，三炮打在同一处。", ECategory::AIM, CBindSlot(KEY_SPACE, KeyModifier::NONE), false,
			{{"Hold", "+toggle cl_mouse_max_distance 80 {dist}; +toggle inp_mousesens 1 {sens}", {}}},
			{{"dist", "Mouse distance", 350, 1, 1000, 10}, {"sens", "Sensitivity", 66, 1, 20000, 1}});
		Add("super_low_sens", "超级低灵敏度", "cfg 包：精度可到 0.01 度。", ECategory::AIM, CBindSlot(KEY_S, 1 << KeyModifier::ALT), true,
			{{"On", "exec 开启超级低灵敏度.cfg", {}}});
		Add("join_team", "加入队伍", "喊话并加入队伍。", ECategory::SERVER, CBindSlot(KEY_0, KeyModifier::NONE), false,
			{{"Join Team", "echo 加入 team; say /team 999", {}},
				{"Both", "echo 加入 team; say /team 999; toggle cl_dummy 0 1; say /team 999; toggle cl_dummy 0 1", {}}});
		Add("practice_mode", "练习模式", "进入服务器练习模式。", ECategory::SERVER, CBindSlot(KEY_9, KeyModifier::NONE), false,
			{{"Practice", "echo 练习模式; say /practice", {}},
				{"Both", "echo 练习模式; say /practice; toggle cl_dummy 0 1; say /practice; toggle cl_dummy 0 1", {}}});
		Add("rescue", "自救", "回到上次离开墙体的位置。", ECategory::SERVER, CBindSlot(KEY_Z, 1 << KeyModifier::CTRL), false,
			{{"Rescue", "echo 自救; say /rescue", {}},
				{"Both", "echo 自救; say /rescue; toggle cl_dummy 0 1; say /rescue; toggle cl_dummy 0 1", {}}});
		Add("lasttp", "回溯", "回到上一次传送的位置。", ECategory::SERVER, CBindSlot(KEY_P, KeyModifier::NONE), false,
			{{"Last teleport", "echo 回溯; say /lasttp", {}},
				{"Both", "echo 回溯; say /lasttp; toggle cl_dummy 0 1; say /lasttp; toggle cl_dummy 0 1", {}}});
		Add("teleport", "传送", "传送到视角中心。", ECategory::SERVER, CBindSlot(KEY_8, KeyModifier::NONE), false,
			{{"Teleport", "echo 传送; say /tp", {}}});
		Add("teleport_cursor", "传送到光标", "传送到鼠标光标处，Kog 常用。", ECategory::SERVER, CBindSlot(KEY_8, KeyModifier::NONE), false,
			{{"Cursor", "echo 传送; say /tc", {}}});
		Add("lock_team", "锁定队伍", "锁定队伍，防止他人加入。", ECategory::SERVER, CBindSlot(KEY_7, KeyModifier::NONE), false,
			{{"Lock", "say /lock", {}}});
		Add("invincible", "无敌模式", "开启后穿过黑水不变黑蛋。", ECategory::SERVER, CBindSlot(KEY_I, KeyModifier::NONE), false,
			{{"Invincible", "say /invincible", {}}});
		Add("team0_mode", "Team 0 模式", "队员自杀不再全队阵亡。", ECategory::SERVER, CBindSlot(KEY_I, KeyModifier::NONE), false,
			{{"Team 0", "say /team0mode", {}}});
		Add("dummy_spec", "分身spec", "本体控制分身旁观。", ECategory::SERVER, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Spec", "toggle cl_dummy 0 1;say /spec;toggle cl_dummy 0 1", {}}});
		Add("unsolo", "出单人模式", "快速离开 solo 区域。", ECategory::SERVER, CBindSlot(KEY_I, KeyModifier::NONE), false,
			{{"Unsolo", "say /unsolo", {}},
				{"Both", "say /unsolo; toggle cl_dummy 0 1; say /unsolo; toggle cl_dummy 0 1", {}}});
		Add("solo_mode", "solo模式", "一键进出 solo 模式。", ECategory::SERVER, CBindSlot(KEY_F8, KeyModifier::NONE), false,
			{{"On", "toggle cl_dummy 0 1;say /team 999;say /lock;toggle cl_dummy 0 1;say /team 888;say /lock", {}},
				{"Off", "say /team 0;toggle cl_dummy 0 1;say /team 0;toggle cl_dummy 0 1", {}}},
			{}, EBindGrouping::ACTION_SET,
			{CBindSlot(KEY_F8, KeyModifier::NONE), CBindSlot(KEY_F9, KeyModifier::NONE)});
		// Q 是原生 +bindwheel / say /spec，V 在 DDRace 下是 say /info：都用 ALT 组合避开。
		Add("pause_spec", "旁观模式", "暂停或消失后旁观他人。", ECategory::SERVER, CBindSlot(KEY_Q, 1 << KeyModifier::ALT), false,
			{{"Pause", "say /pause", {}},
				{"Spec", "say /spec", {}}},
			{}, EBindGrouping::ACTION_SET,
			{// 暂停与旁观是两条不同的命令，同一局里两个都想要。
				CBindSlot(KEY_Q, 1 << KeyModifier::ALT), CBindSlot(KEY_V, 1 << KeyModifier::ALT)});
		Add("ninja_jetpack", "忍者飞行", "把手枪飞行换成忍者样式。", ECategory::SERVER, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Ninja", "say /ninjajetpack", {}}});
		Add("default_zoom", "恢复默认视野", "把视野改回 11。", ECategory::CAMERA, CBindSlot(KEY_MINUS, KeyModifier::NONE), false,
			{{"Zoom 11", "zoom 11", {}}});
		Add("fast_zoom", "快速视野", "按键切换视野大小。", ECategory::CAMERA, CBindSlot(KEY_EQUALS, KeyModifier::NONE), false,
			{{"Default zoom toggle", "toggle cl_default_zoom 5 10; zoom", {}}});
		Add("zoom_hold", "按住缩放", "按住拉远，松开还原。", ECategory::CAMERA, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Hold", "+toggle zoom 1 0", {}}});
		Add("mouse_fast_zoom", "滚轮快速缩放", "滚轮上恢复、下缩小。", ECategory::CAMERA, CBindSlot(KEY_MOUSE_WHEEL_UP, KeyModifier::NONE), false,
			{{"Wheel up", "zoom 11", {}},
				{"Wheel down", "zoom 5", {}}},
			{}, EBindGrouping::ACTION_SET,
			{CBindSlot(KEY_MOUSE_WHEEL_UP, KeyModifier::NONE), CBindSlot(KEY_MOUSE_WHEEL_DOWN, KeyModifier::NONE)});
		Add("mouse_zoom", "滚轮缩放", "滚轮上放大、下缩小。", ECategory::CAMERA, CBindSlot(KEY_MOUSE_WHEEL_UP, KeyModifier::NONE), false,
			{{"Zoom in", "zoom+", {}},
				{"Zoom out", "zoom-", {}}},
			{}, EBindGrouping::ACTION_SET,
			{CBindSlot(KEY_MOUSE_WHEEL_UP, KeyModifier::NONE), CBindSlot(KEY_MOUSE_WHEEL_DOWN, KeyModifier::NONE)});
		Add("no_ninja", "关闭黑蛋皮肤", "不显示忍者黑蛋，改用原皮肤。", ECategory::CAMERA, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Hide ninja", "cl_show_ninja 0", {}}});
		// 玩家昵称由显示范围控制，虚影仍读取旧开关。隐藏时保留准星距离偏好。
		Add("nameplates", "关闭姓名板", "关掉姓名板、战队名与强弱钩。", ECategory::CAMERA, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Hide all", "qm_nameplate_show_scope 0; cl_nameplates 0; cl_nameplates_own 0; cl_nameplates_clan 0; cl_nameplates_strong 0", {}}});
		Add("demo_render", "渲染录像参数", "录像帧率、画质与界面开关。", ECategory::CAMERA, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Render", "cl_video_recorder_fps 60; cl_video_crf 18; cl_video_preset 5; cl_video_show_hook_coll_other 0; cl_video_show_direction 1; cl_video_showhud 0; cl_video_showchat 0; cl_video_sound_enable 0", {}}});
		Add("change_name", "改名字", "一次改本体与分身名字。", ECategory::UTILITY, CBindSlot(KEY_6, KeyModifier::NONE), false,
			{{"Rename", "echo 改名字; player_name XXX; dummy_name XXX", {}}});
		Add("kill_protect", "防自杀", "中键自杀，F5 禁用，F7 超级自杀。", ECategory::UTILITY, CBindSlot(KEY_MOUSE_3, KeyModifier::NONE), false,
			{{"Kill", "echo Kill; kill", {}},
				{"F5 disable", "bind mouse3 \"echo 自救; say /rescue\"", {}},
				{"F6 enable", "bind mouse3 \"echo Kill; kill\"", {}},
				{"F7 super kill", "echo Super Kill; say /kill", {}}},
			{}, EBindGrouping::ACTION_SET,
			{CBindSlot(KEY_MOUSE_3, KeyModifier::NONE), CBindSlot(KEY_F5, KeyModifier::NONE), CBindSlot(KEY_F6, KeyModifier::NONE), CBindSlot(KEY_F7, KeyModifier::NONE)});
		Add("afk_emote", "关闭 AFK 表情", "不显示他人 AFK 的 ZZZ。", ECategory::UTILITY, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Hide AFK", "cl_afk_emote 0", {}}});
		Add("team_ready", "队伍就绪", "在队伍频道发送 ready。", ECategory::UTILITY, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), false,
			{{"Ready", "say_team /ready", {}}});
		// 站点同步的标题与说明集中在生成表里，避免改 API 文案时反复动预设逻辑。
		for(SPreset &Preset : vPresets)
		{
			for(const SBindCardText &Text : s_aBindCardText)
			{
				if(Preset.m_Id == Text.m_pId)
				{
					Preset.m_pTitle = Text.m_pTitle;
					Preset.m_pDescription = Text.m_pDescription;
					break;
				}
			}
		}
		return vPresets;
	}

	// ---- 内置 cfg 正文 ----
	// 站点分发的 cfg 包没有随包分发，所以按命令语义重写成等价的最小版本：只保留
	// 「按下这个键之后要发生什么」，去掉作者的配色链、多文件互相 exec 与说明文字。
	// 约束与站点 wiki / 控制台一致：分号 = 同帧执行（没有 sleep / if / 循环），
	// 单行 <= 255 字节，bind 嵌套 <= 5 层（MAX_NESTING_DEPTH）。文件之间互相 exec
	// 的只有本预设自己的另一份 cfg（开/关），UI 安装时会把一个预设的全部 cfg
	// 一起写盘，因此状态机不会指向不存在的文件。
	struct SBuiltinCfg
	{
		const char *m_pPresetId;
		const char *m_pVariantLabel;
		const char *m_pContent;
	};

	const std::vector<SBuiltinCfg> &BuiltinCfgs()
	{
		static const std::vector<SBuiltinCfg> s_vCfgs = {
			{"three_tiles_jump", "Hint", R"CFG(# QmClient built-in cfg: three-tile water jump hints
# right side: .62 .63 .66 .81 / left side: .16 .31 .34
echo 3-tile water jump: right .62 .63 .66 .81
echo 3-tile water jump: left .16 .31 .34
)CFG"},
			{"delay_jump", "On", R"CFG(# QmClient built-in cfg: delay jump (14/25 ticks in demo time, about 560 ms)
# the console has no sleep, so the direction key is extended and the jump fires with it
cl_message_client_color green
echo Delay jump ON: hold a direction, then press jump
+right; +jump
)CFG"},
			{"keys_lock", "On", R"CFG(# QmClient built-in cfg: key lock on (normal lock + sync lock)
cl_message_client_color green
echo Key lock ON
cl_dummy_resetonswitch 0
cl_dummy_control 0
bind b exec qm_bind/qm_bind_keys_lock_off.cfg
)CFG"},
			{"keys_lock", "Off", R"CFG(# QmClient built-in cfg: key lock off (lock + sync lock + dummy control)
cl_message_client_color green
echo Key lock OFF
cl_dummy_resetonswitch 1
cl_dummy_control 0
dummy_reset
bind b exec qm_bind/qm_bind_keys_lock_on.cfg
)CFG"},
			{"auto_hammer", "On", R"CFG(# QmClient built-in cfg: auto hammer on
cl_message_client_color green
echo Auto hammer ON: the dummy switches to hammer when you fire
+weapon1
cl_dummy_hammer 1
bind mouse1 "+fire; +toggle cl_dummy_hammer 1 0"
bind 1 exec qm_bind/qm_bind_auto_hammer_off.cfg
)CFG"},
			{"auto_hammer", "Off", R"CFG(# QmClient built-in cfg: auto hammer off
cl_message_client_color green
echo Auto hammer OFF: gun mode restored
cl_dummy_hammer 0
bind mouse1 +fire
bind 1 exec qm_bind/qm_bind_auto_hammer_on.cfg
)CFG"},
			{"dummy_control", "Toggle", R"CFG(# QmClient built-in cfg: one key toggles dummy control
cl_message_client_color green
echo Dummy control: press grave to toggle
bind grave toggle cl_dummy_control 0 1
)CFG"},
			{"df_hdf_switch", "No stuck", R"CFG(# QmClient built-in cfg: deep fly without stuck hammer
# fire is cleared first, so DF -> HDF -> DF never eats the first hammer
cl_message_client_color green
echo DF (no stuck) ON
bind mouse1 "dummy_reset; +fire; +toggle cl_dummy_hammer 1 0"
bind mouse2 +hook
)CFG"},
			{"df_hdf_switch", "Classic", R"CFG(# QmClient built-in cfg: classic deep fly
cl_message_client_color green
echo DF (classic) ON: press F for normal mode
bind mouse1 "+fire; +toggle cl_dummy_hammer 1 0"
bind mouse2 +hook
bind f "cl_dummy_hammer 0; bind mouse1 +fire; bind mouse2 +hook"
)CFG"},
			{"shitfly", "On", R"CFG(# QmClient built-in cfg: shitfly mode on
cl_message_client_color green
echo Shitfly ON: left hammers, right hooks with the dummy
cl_dummy_control 1
cl_dummy_copy_moves 1
bind mouse1 "+toggle cl_dummy_hammer 1 0"
bind mouse2 "+hook; +toggle cl_dummy_hook 1 0"
)CFG"},
			{"hookfly", "Body view", R"CFG(# QmClient built-in cfg: hookfly, body view
cl_message_client_color green
echo Hookfly ON (body view): shift hooks, Q/E move the dummy
cl_dummy_control 1
cl_dummy_copy_moves 0
bind shift "+hook"
bind q "+left"
bind e "+right"
)CFG"},
			{"hookfly", "Main view", R"CFG(# QmClient built-in cfg: hookfly, main view
cl_message_client_color green
echo Hookfly ON (main view): shift hooks with copy moves
cl_dummy_control 0
cl_dummy_copy_moves 1
bind shift "+hook"
)CFG"},
			{"kog_mode", "On", R"CFG(# QmClient built-in cfg: KOG mode on
cl_message_client_color green
echo KOG mode ON: right hooks and keeps the gun, left hammers
cl_dummy_restore_weapon 1
bind mouse1 "+fire; +toggle cl_dummy_hammer 1 0"
bind mouse2 "+hook"
)CFG"},
			{"gun_hammer_switch", "On", R"CFG(# QmClient built-in cfg: side buttons switch only gun and hammer
cl_message_client_color green
echo Gun/hammer switch ON
bind mouse4 +weapon1
bind mouse5 +weapon2
)CFG"},
			{"weapon_master", "On", R"CFG(# QmClient built-in cfg: weapon master
# 3/4/5 pick a starting weapon, then every left click fires it
cl_message_client_color green
echo Weapon master ON: press 3, 4 or 5, then left click
bind 3 "bind mouse1 \"+weapon3; +fire\""
bind 4 "bind mouse1 \"+weapon4; +fire\""
bind 5 "bind mouse1 \"+weapon5; +fire\""
)CFG"},
			{"super_low_sens", "On", R"CFG(# QmClient built-in cfg: super low sensitivity (0.01 degree precision)
cl_message_client_color green
echo Super low sensitivity ON: hold ALT+S to aim slowly
cl_show_hook_coll_own 2
bind alt+s "+toggle_restore inp_mousesens 1; +toggle_restore cl_mouse_max_distance 1"
)CFG"},
		};
		return s_vCfgs;
	}

	const SBuiltinCfg *FindBuiltinCfg(const qm_bind_workshop::SPreset &Preset, size_t VariantIndex)
	{
		if(VariantIndex >= Preset.m_vVariants.size())
			return nullptr;
		const char *pLabel = Preset.m_vVariants[VariantIndex].m_Label.c_str();
		for(const SBuiltinCfg &Cfg : BuiltinCfgs())
		{
			if(Preset.m_Id == Cfg.m_pPresetId && str_comp(pLabel, Cfg.m_pVariantLabel) == 0)
				return &Cfg;
		}
		return nullptr;
	}
}

namespace qm_bind_workshop
{
	const std::vector<SPreset> &BuiltinPresets()
	{
		static const std::vector<SPreset> s_vPresets = MakeBuiltinPresets();
		return s_vPresets;
	}

	const char *CategoryLabel(ECategory Category)
	{
		switch(Category)
		{
		case ECategory::ALL: return "All";
		case ECategory::MOVEMENT: return "Movement";
		case ECategory::DUMMY: return "Dummy";
		case ECategory::FLYING: return "Flying";
		case ECategory::WEAPON: return "Weapon";
		case ECategory::AIM: return "Aim";
		case ECategory::SERVER: return "Server";
		case ECategory::CAMERA: return "Camera";
		case ECategory::UTILITY: return "Utility";
		// NUM 不是可选分类：显式列出来只为让 -Wswitch 继续要求全枚举覆盖，
		// 真正的分类一个都不会落到这里。
		case ECategory::NUM: break;
		}
		return "All";
	}

	const char *ModeLabel(EMode Mode)
	{
		switch(Mode)
		{
		case EMode::ONCE: return "Execute once";
		case EMode::HOLD: return "Hold";
		case EMode::TOGGLE: return "Toggle";
		default: return "Execute once";
		}
	}

	const char *SourceLabel(ESource Source)
	{
		switch(Source)
		{
		case ESource::BUILTIN: return "Built-in";
		case ESource::IMPORTED: return "Imported";
		case ESource::USER: return "User";
		default: return "Built-in";
		}
	}

	EMode InferMode(std::string_view Command)
	{
		const std::string Lowered = Lower(Command);
		if(Lowered.find("+toggle") != std::string::npos || Lowered.find("+") != std::string::npos)
			return EMode::HOLD;
		if(Lowered.find("toggle") != std::string::npos)
			return EMode::TOGGLE;
		return EMode::ONCE;
	}

	bool MatchesQuery(const SPreset &Preset, std::string_view Query, const char *(*pLocalize)(const char *))
	{
		const std::string Title = pLocalize != nullptr ? pLocalize(Preset.m_pTitle) : Preset.m_pTitle;
		const std::string Description = pLocalize != nullptr ? pLocalize(Preset.m_pDescription) : Preset.m_pDescription;
		if(Contains(Title, Query) || Contains(Description, Query) || Contains(Preset.m_Id, Query))
			return true;
		for(const SVariant &Variant : Preset.m_vVariants)
		{
			if(Contains(Variant.m_Command, Query) || Contains(Variant.m_Label, Query))
				return true;
			for(const std::string &Tag : Variant.m_vTags)
				if(Contains(Tag, Query))
					return true;
		}
		return false;
	}

	std::vector<size_t> FilterPresets(const std::vector<SPreset> &vPresets, ECategory Category, std::string_view Query, const char *(*pLocalize)(const char *))
	{
		std::vector<size_t> vResult;
		vResult.reserve(vPresets.size());
		for(size_t Index = 0; Index < vPresets.size(); ++Index)
		{
			const SPreset &Preset = vPresets[Index];
			// 分类只在没有查询串时过滤：搜索是跨分类的，选中某个胶囊也能搜到别类的预设，
			// 清空查询后分类重新生效。
			if(Query.empty() && Category != ECategory::ALL && Preset.m_Category != Category)
				continue;
			if(!MatchesQuery(Preset, Query, pLocalize))
				continue;
			vResult.push_back(Index);
		}
		return vResult;
	}

	size_t CountCategory(const std::vector<SPreset> &vPresets, ECategory Category)
	{
		if(Category == ECategory::ALL)
			return vPresets.size();
		return static_cast<size_t>(std::count_if(vPresets.begin(), vPresets.end(), [Category](const SPreset &Preset) { return Preset.m_Category == Category; }));
	}

	// ---- 参数校验与命令生成 ----
	int ClampParamValue(const SPresetParam &Param, int Value)
	{
		// 范围写反（Max < Min）时按默认值处理，不让 UI 拿到一个随机数。
		if(Param.m_Max < Param.m_Min)
			return Param.m_Default;
		return std::clamp(Value, Param.m_Min, Param.m_Max);
	}

	int StepParamValue(const SPresetParam &Param, int Value, int Direction, int Steps)
	{
		const int Current = ClampParamValue(Param, Value);
		if(Direction == 0 || Steps == 0)
			return Current;
		const int Step = Param.m_Step != 0 ? Param.m_Step : 1;
		// 先用 64 位累加再夹紧：极端范围（1..20000、步长 1e8）也不会溢出。
		const long long Delta = static_cast<long long>(Step) * static_cast<long long>(Steps) * (Direction > 0 ? 1LL : -1LL);
		const long long Next = static_cast<long long>(Current) + Delta;
		const long long Bounded = std::clamp<long long>(Next, std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
		return ClampParamValue(Param, static_cast<int>(Bounded));
	}

	std::array<int, MAX_PRESET_PARAMS> ResolveParamValues(const SPreset &Preset, const int *pValues, size_t Count)
	{
		std::array<int, MAX_PRESET_PARAMS> aValues{};
		const size_t Num = std::min(Preset.m_vParams.size(), MAX_PRESET_PARAMS);
		for(size_t Index = 0; Index < Num; ++Index)
		{
			const SPresetParam &Param = Preset.m_vParams[Index];
			const int Requested = (pValues != nullptr && Index < Count) ? pValues[Index] : Param.m_Default;
			aValues[Index] = ClampParamValue(Param, Requested);
		}
		return aValues;
	}

	namespace
	{
		void ReplaceToken(std::string &rText, std::string_view Token, const std::string &Value)
		{
			if(Token.empty())
				return;
			size_t Pos = 0;
			while((Pos = rText.find(Token, Pos)) != std::string::npos)
			{
				rText.replace(Pos, Token.size(), Value);
				Pos += Value.size();
			}
		}
	}

	std::string ResolveVariantCommand(const SPreset &Preset, size_t VariantIndex, const int *pValues, size_t Count)
	{
		if(VariantIndex >= Preset.m_vVariants.size())
			return {};
		std::string Command = Preset.m_vVariants[VariantIndex].m_Command;
		const std::array<int, MAX_PRESET_PARAMS> aValues = ResolveParamValues(Preset, pValues, Count);
		const size_t Num = std::min(Preset.m_vParams.size(), MAX_PRESET_PARAMS);
		// 先替换命名 token（{sens} 这类）：两个参数同时出现时不会串位。
		for(size_t Index = 0; Index < Num; ++Index)
		{
			const char *pToken = Preset.m_vParams[Index].m_pToken;
			if(pToken == nullptr || pToken[0] == 0)
				continue;
			char aToken[48];
			str_format(aToken, sizeof(aToken), "{%s}", pToken);
			ReplaceToken(Command, aToken, std::to_string(aValues[Index]));
		}
		// 再按参数顺序吃掉裸写的 %d：站点命令原文里常见 `+toggle x 2 %d` 这种写法。
		for(size_t Index = 0; Index < Num; ++Index)
		{
			const size_t Pos = Command.find("%d");
			if(Pos == std::string::npos)
				break;
			Command.replace(Pos, 2, std::to_string(aValues[Index]));
		}
		return Command;
	}

	namespace
	{
		std::string_view TrimView(std::string_view Text)
		{
			while(!Text.empty() && (Text.front() == ' ' || Text.front() == '\t' || Text.front() == '\r'))
				Text.remove_prefix(1);
			while(!Text.empty() && (Text.back() == ' ' || Text.back() == '\t' || Text.back() == '\r'))
				Text.remove_suffix(1);
			return Text;
		}

		bool ParseVariantMarker(std::string &rLine, int &rVariant)
		{
			constexpr std::string_view s_Open = "【";
			constexpr std::string_view s_Scheme = "方案";
			constexpr std::string_view s_Close = "】";
			const size_t Pos = rLine.find(s_Open);
			if(Pos == std::string::npos)
				return false;
			size_t Cursor = Pos + s_Open.size();
			auto SkipSpaces = [&rLine, &Cursor]() {
				while(Cursor < rLine.size() && (rLine[Cursor] == ' ' || rLine[Cursor] == '\t'))
					++Cursor;
			};
			SkipSpaces();
			if(rLine.compare(Cursor, s_Scheme.size(), s_Scheme) != 0)
				return false;
			Cursor += s_Scheme.size();
			SkipSpaces();
			int Value = 0;
			bool HasDigit = false;
			while(Cursor < rLine.size() && rLine[Cursor] >= '0' && rLine[Cursor] <= '9')
			{
				Value = Value * 10 + (rLine[Cursor] - '0');
				HasDigit = true;
				++Cursor;
			}
			if(!HasDigit)
				return false;
			SkipSpaces();
			if(rLine.compare(Cursor, s_Close.size(), s_Close) != 0)
				return false;
			Cursor += s_Close.size();
			while(Cursor < rLine.size() && (rLine[Cursor] == ' ' || rLine[Cursor] == '\t'))
				++Cursor;
			rLine.erase(Pos, Cursor - Pos);
			rVariant = Value;
			return true;
		}

		std::string CleanDescriptionLine(std::string_view Line)
		{
			std::string Clean;
			Clean.reserve(Line.size());
			for(size_t Index = 0; Index < Line.size();)
			{
				if(Line.substr(Index, 2) == "**")
				{
					Index += 2;
					continue;
				}
				if(Line[Index] == '`')
				{
					++Index;
					continue;
				}
				Clean.push_back(Line[Index]);
				++Index;
			}
			return Clean;
		}
	} // namespace

	std::string FormatPresetDescription(std::string_view Description, size_t VariantIndex)
	{
		if(Description.empty())
			return {};
		const int WantedVariant = static_cast<int>(VariantIndex) + 1;
		std::string Result;
		size_t Start = 0;
		while(Start <= Description.size())
		{
			const size_t End = Description.find('\n', Start);
			std::string_view Line = Description.substr(Start, End == std::string_view::npos ? std::string_view::npos : End - Start);
			Line = TrimView(Line);
			if(!Line.empty())
			{
				std::string LineBuffer(Line);
				int Marker = 0;
				const bool HasMarker = ParseVariantMarker(LineBuffer, Marker);
				if(HasMarker && Marker != WantedVariant)
				{
					if(End == std::string_view::npos)
						break;
					Start = End + 1;
					continue;
				}
				const std::string_view Cleaned = TrimView(LineBuffer);
				if(!Cleaned.empty())
				{
					if(!Result.empty())
						Result.push_back('\n');
					Result += CleanDescriptionLine(Cleaned);
				}
			}
			if(End == std::string_view::npos)
				break;
			Start = End + 1;
		}
		if(Result.empty())
			return CleanDescriptionLine(TrimView(Description));
		return Result;
	}

	bool VariantRequiresCfg(const SVariant &Variant)
	{
		return Lower(Variant.m_Command).find("exec ") != std::string::npos;
	}

	// ---- 内置 cfg：文件名、exec 命令与正文 ----
	namespace
	{
		// 变体标签 → 文件名词干：只留小写 ASCII 字母数字，其余折叠成一个下划线。
		// 内置 cfg 的文件名要稳定可预期（exec 相对路径会被写进 bind），
		// 因此这里不复用编辑器那套「用户文件名」规范化。
		std::string SlugifyToken(std::string_view Text)
		{
			std::string Result;
			bool LastUnderscore = false;
			for(const char Character : Text)
			{
				const unsigned char Byte = static_cast<unsigned char>(Character);
				if((Byte >= 'a' && Byte <= 'z') || (Byte >= '0' && Byte <= '9'))
				{
					Result.push_back(Character);
					LastUnderscore = false;
				}
				else if(Byte >= 'A' && Byte <= 'Z')
				{
					Result.push_back(static_cast<char>(Byte - 'A' + 'a'));
					LastUnderscore = false;
				}
				else if(!LastUnderscore && !Result.empty())
				{
					Result.push_back('_');
					LastUnderscore = true;
				}
			}
			while(!Result.empty() && Result.back() == '_')
				Result.pop_back();
			return Result;
		}
	} // namespace

	std::string CfgFileName(const SPreset &Preset, size_t VariantIndex)
	{
		if(VariantIndex >= Preset.m_vVariants.size())
			return {};
		// 一个预设的多个变体（开 / 关）各写一份文件，文件名必须唯一且稳定：
		// 覆盖安装不会留下旧版本的残片，exec 的相对路径也不会随 UI 变化。
		std::string Name = CFG_FOLDER;
		Name += '/';
		Name += "qm_bind_";
		Name += Preset.m_Id;
		Name += '_';
		Name += SlugifyToken(Preset.m_vVariants[VariantIndex].m_Label);
		Name += ".cfg";
		return Name;
	}

	std::string CfgExecCommand(const SPreset &Preset, size_t VariantIndex)
	{
		const std::string FileName = CfgFileName(Preset, VariantIndex);
		if(FileName.empty())
			return {};
		return "exec " + FileName;
	}

	bool HasBuiltinCfg(const SPreset &Preset, size_t VariantIndex)
	{
		return FindBuiltinCfg(Preset, VariantIndex) != nullptr;
	}

	bool HasCompleteBuiltinCfgSet(IStorage &Storage, const SPreset &Preset)
	{
		bool Found = false;
		for(size_t Variant = 0; Variant < Preset.m_vVariants.size(); ++Variant)
		{
			if(!HasBuiltinCfg(Preset, Variant))
				continue;
			if(!Storage.FileExists(CfgFileName(Preset, Variant).c_str(), IStorage::TYPE_SAVE))
				return false;
			Found = true;
		}
		return Found;
	}

	std::string BuildCfgContent(const SPreset &Preset, size_t VariantIndex)
	{
		const SBuiltinCfg *pCfg = FindBuiltinCfg(Preset, VariantIndex);
		if(pCfg == nullptr || pCfg->m_pContent == nullptr)
			return {};
		return pCfg->m_pContent;
	}

	bool SaveCfgFile(IStorage &Storage, const char *pFileName, std::string_view Content, char *pFullPath, unsigned FullPathSize, bool ReplaceExisting) noexcept
	{
		if(pFileName == nullptr || pFileName[0] == '\0' || Content.size() > std::numeric_limits<unsigned>::max())
			return false;
		try
		{
			char aTargetPath[IO_MAX_PATH_LENGTH * 2] = {};
			Storage.GetCompletePath(IStorage::TYPE_SAVE, pFileName, aTargetPath, sizeof(aTargetPath));
			static std::atomic<uint64_t> s_NextCandidate{0};
			for(int Attempt = 0; Attempt < 32; ++Attempt)
			{
				char aSuffix[64];
				str_format(aSuffix, sizeof(aSuffix), ".%d.%llu.tmp", pid(), static_cast<unsigned long long>(s_NextCandidate.fetch_add(1, std::memory_order_relaxed)));
				char aCandidate[IO_MAX_PATH_LENGTH];
				if(aTargetPath[0] == '\0' || str_length(aTargetPath) + str_length(aSuffix) >= IO_MAX_PATH_LENGTH ||
					str_format(aCandidate, sizeof(aCandidate), "%s%s", pFileName, aSuffix) >= IO_MAX_PATH_LENGTH)
					return false;
				IOHANDLE File = Storage.OpenFile(aCandidate, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE);
				if(File == nullptr)
				{
					if(Storage.FileExists(aCandidate, IStorage::TYPE_SAVE) || Storage.FolderExists(aCandidate, IStorage::TYPE_SAVE))
						continue;
					return false;
				}
				struct SCandidateCleanup
				{
					IStorage &m_Storage;
					const char *m_pName;
					bool m_Active = true;

					~SCandidateCleanup()
					{
						try
						{
							if(m_Active)
								m_Storage.RemoveFile(m_pName, IStorage::TYPE_SAVE);
						}
						catch(...)
						{
							// 清理失败不改变保存结果。
						}
					}
				} Cleanup{Storage, aCandidate};
				const bool Written = (Content.empty() || io_write(File, Content.data(), static_cast<unsigned>(Content.size())) == Content.size()) && io_error(File) == 0;
				const bool Synced = Written && io_sync(File) == 0;
				const bool Closed = io_close(File) == 0;
				if(!Synced || !Closed)
					return false;
				const bool Installed = ReplaceExisting ?
							       Storage.RenameFile(aCandidate, pFileName, IStorage::TYPE_SAVE, false) :
							       Storage.MoveFileNoReplace(aCandidate, pFileName, IStorage::TYPE_SAVE);
				if(!Installed)
					return false;
				Cleanup.m_Active = false;
				if(pFullPath != nullptr && FullPathSize != 0)
					str_copy(pFullPath, aTargetPath, FullPathSize);
				return true;
			}
		}
		catch(...)
		{
			return false;
		}
		return false;
	}

	size_t FindCfgViolation(std::string_view Content)
	{
		size_t LineNumber = 0;
		size_t Start = 0;
		while(true)
		{
			const size_t End = Content.find('\n', Start);
			const size_t Length = End == std::string_view::npos ? Content.size() - Start : End - Start;
			++LineNumber;
			size_t LineLength = Length;
			if(LineLength > 0 && Content[Start + LineLength - 1] == static_cast<char>(13))
				--LineLength;
			if(LineLength > CFG_MAX_LINE_BYTES)
				return LineNumber;
			if(CountNesting(Content.substr(Start, Length)) > MAX_NESTING_DEPTH)
				return LineNumber;
			if(End == std::string_view::npos)
				break;
			Start = End + 1;
		}
		return 0;
	}

	bool IsActionSet(const SPreset &Preset)
	{
		return Preset.m_Grouping == EBindGrouping::ACTION_SET;
	}

	size_t KeySlotCount(const SPreset &Preset)
	{
		if(!IsActionSet(Preset) || Preset.m_vVariants.empty())
			return 1;
		return Preset.m_vVariants.size();
	}

	CBindSlot RecommendedSlotFor(const SPreset &Preset, size_t VariantIndex)
	{
		if(VariantIndex < Preset.m_vVariantSlots.size())
			return Preset.m_vVariantSlots[VariantIndex];
		return Preset.m_RecommendedSlot;
	}

	bool SApplyPlan::HasConflicts() const
	{
		if(!m_vSkipped.empty())
			return true;
		for(const SApplyEntry &Entry : m_vEntries)
		{
			if(Entry.m_Conflicts != APPLY_CONFLICT_NONE)
				return true;
		}
		return false;
	}

	size_t SApplyPlan::ConflictCount() const
	{
		size_t Count = m_vSkipped.size();
		for(const SApplyEntry &Entry : m_vEntries)
		{
			if(Entry.m_Conflicts != APPLY_CONFLICT_NONE)
				++Count;
		}
		return Count;
	}

	static bool ReadPreviousBind(SApplyEntry &Entry, const FBoundCommand &GetBoundCommand)
	{
		std::string Current = GetBoundCommand(Entry.m_Slot);
		if(Current == Entry.m_Previous)
			return false;
		Entry.m_Previous = std::move(Current);
		Entry.m_Overwrite = !Entry.m_Previous.empty();
		Entry.m_Conflicts &= ~APPLY_CONFLICT_OVERWRITE;
		if(Entry.m_Overwrite && Entry.m_Previous != Entry.m_Command)
			Entry.m_Conflicts |= APPLY_CONFLICT_OVERWRITE;
		return true;
	}

	SApplyPlan MakePresetPlan(const SPreset &Preset, size_t VariantIndex, const std::vector<CBindSlot> &vSlots,
		const FBoundCommand &GetBoundCommand, const int *pParamValues, size_t NumParamValues, bool CfgInstalled)
	{
		SApplyPlan Plan;
		// 哪些变体进这份计划：一组动作全部进，互斥方案只有选中的那一个。
		std::vector<size_t> vVariants;
		if(IsActionSet(Preset))
		{
			vVariants.reserve(Preset.m_vVariants.size());
			for(size_t Index = 0; Index < Preset.m_vVariants.size(); ++Index)
				vVariants.push_back(Index);
		}
		else if(VariantIndex < Preset.m_vVariants.size())
			vVariants.push_back(VariantIndex);
		if(vVariants.empty())
			return Plan;
		// cfg 门控先整体过一遍：一组动作不能只装一半，缺一份就整份计划为空。
		for(const size_t Variant : vVariants)
		{
			if(VariantRequiresCfg(Preset.m_vVariants[Variant]) && !CfgInstalled)
				return Plan;
		}
		// 互斥方案只有一个键槽；一组动作按变体下标各取各的。
		const bool PerVariantSlots = IsActionSet(Preset);
		for(const size_t Variant : vVariants)
		{
			const size_t SlotIndex = PerVariantSlots ? Variant : 0;
			CBindSlot Slot = SlotIndex < vSlots.size() ? vSlots[SlotIndex] : CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
			if(Slot.m_Key == KEY_UNKNOWN)
				Slot = RecommendedSlotFor(Preset, Variant);
			if(Slot.m_Key == KEY_UNKNOWN)
				continue; // 没有键可用：跳过这个变体，别写一条打到 KEY_UNKNOWN 的 bind
			SApplyEntry Entry;
			Entry.m_Slot = Slot;
			Entry.m_Variant = Variant;
			Entry.m_Command = VariantRequiresCfg(Preset.m_vVariants[Variant]) ?
						  CfgExecCommand(Preset, Variant) :
						  ResolveVariantCommand(Preset, Variant, pParamValues, NumParamValues);
			if(Entry.m_Command.empty())
				continue;
			// 一个键在一份计划里只写一次：先出现的那条留在写入序列里，后面的整条丢掉。
			// 这样 UI 按计划顺序逐条 Bind 就是「先写的生效」，而不是被后面那条顶掉。
			bool Duplicate = false;
			for(const SApplyEntry &Earlier : Plan.m_vEntries)
			{
				if(Earlier.m_Slot == Entry.m_Slot)
				{
					Duplicate = true;
					break;
				}
			}
			if(Duplicate)
			{
				SSkippedApplyEntry Skipped;
				Skipped.m_Slot = Entry.m_Slot;
				Skipped.m_Variant = Entry.m_Variant;
				Skipped.m_Command = std::move(Entry.m_Command);
				Plan.m_vSkipped.push_back(std::move(Skipped));
				continue;
			}
			if(GetBoundCommand)
				ReadPreviousBind(Entry, GetBoundCommand);
			Plan.m_vEntries.push_back(std::move(Entry));
		}
		return Plan;
	}

	std::string DescribePlanDiff(const SApplyPlan &Plan, const FGetKeyName &GetKeyName)
	{
		std::string Result;
		for(const SApplyEntry &Entry : Plan.m_vEntries)
		{
			char aKeyName[128] = {};
			if(GetKeyName)
				GetKeyName(Entry.m_Slot.m_Key, Entry.m_Slot.m_ModifierMask, aKeyName, sizeof(aKeyName));
			Result += aKeyName[0] != '\0' ? aKeyName : "?";
			Result += Entry.m_Overwrite ? ": " : ": + ";
			if(Entry.m_Overwrite)
				Result += Entry.m_Previous + " -> ";
			Result += Entry.m_Command;
			Result += "\n";
		}
		return Result;
	}

	void CApplyUndo::Record(const SApplyPlan &Plan)
	{
		std::vector<SRestoreEntry> vEntries;
		vEntries.reserve(Plan.m_vEntries.size());
		for(const SApplyEntry &Entry : Plan.m_vEntries)
		{
			SRestoreEntry Restore;
			Restore.m_Slot = Entry.m_Slot;
			Restore.m_Command = Entry.m_Previous;
			Restore.m_AppliedCommand = Entry.m_Command;
			Restore.m_HadBind = !Entry.m_Previous.empty();
			vEntries.push_back(std::move(Restore));
		}
		m_vEntries.swap(vEntries);
	}

	bool CApplyUndo::Covers(const CBindSlot &Slot) const
	{
		for(const SRestoreEntry &Entry : m_vEntries)
		{
			if(Entry.m_Slot == Slot)
				return true;
		}
		return false;
	}

	bool ApplyPresetPlan(SApplyPlan &Plan, CApplyUndo &Undo, const FBoundCommand &GetBoundCommand, const FBinder &Binder)
	{
		if(!Plan.Valid() || !GetBoundCommand || !Binder)
			return false;
		bool Changed = false;
		for(SApplyEntry &Entry : Plan.m_vEntries)
			Changed |= ReadPreviousBind(Entry, GetBoundCommand);
		if(Changed)
			return false;

		Undo.Record(Plan);
		for(const SApplyEntry &Entry : Plan.m_vEntries)
			Binder(Entry.m_Slot, Entry.m_Command.c_str());
		return true;
	}

	size_t RestoreUndo(const CApplyUndo &Undo, const FBoundCommand &GetBoundCommand, const FBinder &Binder)
	{
		if(!GetBoundCommand || !Binder)
			return 0;
		size_t Restored = 0;
		for(const SRestoreEntry &Entry : Undo.Entries())
		{
			if(GetBoundCommand(Entry.m_Slot) != Entry.m_AppliedCommand)
				continue;
			// 原来没绑的键写空串：空命令等于解绑那个 (键, 修饰键) 槽位。
			Binder(Entry.m_Slot, Entry.m_HadBind ? Entry.m_Command.c_str() : "");
			++Restored;
		}
		return Restored;
	}

	std::vector<SOccupancyEntry> BuildOccupancy(const FGetCommand &GetCommand, const FGetKeyName &GetKeyName)
	{
		std::vector<SOccupancyEntry> vEntries;
		for(int Modifier = 0; Modifier < KeyModifier::COMBINATION_COUNT; ++Modifier)
		{
			for(int Key = KEY_FIRST; Key < KEY_LAST; ++Key)
			{
				const char *pCommand = GetCommand(Key, Modifier);
				if(pCommand == nullptr || pCommand[0] == '\0')
					continue;
				SOccupancyEntry Entry;
				Entry.m_Slot = CBindSlot(Key, Modifier);
				char aKeyName[128] = {};
				GetKeyName(Key, Modifier, aKeyName, sizeof(aKeyName));
				Entry.m_KeyName = aKeyName;
				Entry.m_Command = pCommand;
				if(std::string_view(pCommand).find(';') != std::string_view::npos)
					Entry.m_Flags |= OCCUPANCY_MULTI_ACTION;
				vEntries.push_back(std::move(Entry));
			}
		}
		// 同功能按键：同一个命令挂在两颗以上不同的物理键上。同键换修饰键（q 与 alt+q
		// 都是 say /pause）只是同一颗键的两种按法，不算「另一个键干同一个活」。
		std::map<std::string, std::set<int>> aCommandKeys;
		for(const SOccupancyEntry &Entry : vEntries)
			aCommandKeys[Entry.m_Command].insert(Entry.m_Slot.m_Key);
		for(SOccupancyEntry &Entry : vEntries)
		{
			const auto It = aCommandKeys.find(Entry.m_Command);
			if(It != aCommandKeys.end() && It->second.size() > 1)
				Entry.m_Flags |= OCCUPANCY_SHARED_FUNCTION;
		}
		std::stable_sort(vEntries.begin(), vEntries.end(), [](const SOccupancyEntry &A, const SOccupancyEntry &B) {
			if(A.m_Flags != B.m_Flags)
				return A.m_Flags > B.m_Flags;
			if(A.m_Slot.m_ModifierMask != B.m_Slot.m_ModifierMask)
				return A.m_Slot.m_ModifierMask < B.m_Slot.m_ModifierMask;
			return A.m_Slot.m_Key < B.m_Slot.m_Key;
		});
		return vEntries;
	}

} // namespace qm_bind_workshop
