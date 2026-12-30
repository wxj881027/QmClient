#include "QmCardRegistry.h"

#include "QmStableIdIndex.h"
#include "SettingsSearchQuery.h"

#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/shared/localization.h>

#include <game/client/QmUi/cards/QmCardCatalogSearch.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <new>
#include <span>
#include <stdexcept>
#include <utility>

namespace qm_card_registry
{

	// 设置项按所属卡登记，搜索使用原文、本地化标签和配置名，不依赖卡片是否打开过。

	static constexpr const char *s_apTClientMainCards[] = {
		"tclient:visual-font-cursor",
		"tclient:visual-nameplates",
		"tclient:visual-effects",
		"tclient:input",
		"tclient:anti-latency-tools",
		"tclient:improved-anti-ping",
		"tclient:execute-on-join",
		"tclient:voting",
		"tclient:auto-reply",
		"tclient:player-indicator",
		"tclient:pet",
		"tclient:hud",
		"tclient:tee-status-bar",
		"tclient:ghost-tools",
		"tclient:rainbow",
		"tclient:tee-trails",
		"tclient:background-draw",
		"tclient:finish-name",
	};

	bool IsTClientMainCard(const char *pStableId)
	{
		if(pStableId == nullptr)
			return false;
		for(const char *pMainCard : s_apTClientMainCards)
			if(str_comp(pStableId, pMainCard) == 0)
				return true;
		return false;
	}

	bool IsTClientMainCardsLegacyLeft(const qm_card_order::CModel &Model)
	{
		int TClientCardCount = 0;
		for(int EntryIndex = 0; EntryIndex < Model.Count(); ++EntryIndex)
		{
			const qm_card_order::SEntry &Entry = Model.Entry(EntryIndex);
			if(Entry.m_pDefaultTab != nullptr && str_comp(Entry.m_pDefaultTab, "tclient") == 0)
			{
				if(!IsTClientMainCard(Entry.m_pStableId))
					return false;
				++TClientCardCount;
			}
		}
		if(TClientCardCount != static_cast<int>(std::size(s_apTClientMainCards)))
			return false;

		for(size_t Index = 0; Index < std::size(s_apTClientMainCards); ++Index)
		{
			const int EntryIndex = Model.FindByStableId(s_apTClientMainCards[Index]);
			if(EntryIndex < 0)
				return false;
			const qm_card_order::SEntry &Entry = Model.Entry(EntryIndex);
			if(Entry.m_pDefaultTab == nullptr || str_comp(Entry.m_pDefaultTab, "tclient") != 0 || Entry.m_Column != 1 || Entry.m_OrderInColumn != static_cast<int>(Index))
				return false;
		}
		return true;
	}

	bool MoveTClientMainCardsToAlternatingColumns(qm_card_order::CModel &Model)
	{
		if(!IsTClientMainCardsLegacyLeft(Model))
			return false;
		for(size_t Index = 0; Index < std::size(s_apTClientMainCards); ++Index)
			Model.MoveToTab(s_apTClientMainCards[Index], "tclient", Index % 2 == 0 ? 1 : 2, static_cast<int>(Index / 2));
		return true;
	}

	ETClientMainCardsMigrationResult MigrateTClientMainCardsToAlternatingColumns(qm_card_order::CModel &Model, char *pSerialized, const int SerializedSize)
	try
	{
		if(!IsTClientMainCardsLegacyLeft(Model))
		{
			if(!Model.IsDirty())
				return ETClientMainCardsMigrationResult::NOT_LEGACY;
			return Model.Serialize(pSerialized, SerializedSize) ? ETClientMainCardsMigrationResult::PERSISTED_DIRTY : ETClientMainCardsMigrationResult::PERSIST_FAILED;
		}

		std::vector<qm_card_order::SEntry> vCandidateEntries;
		vCandidateEntries.reserve(Model.Count());
		for(int EntryIndex = 0; EntryIndex < Model.Count(); ++EntryIndex)
			vCandidateEntries.push_back(Model.Entry(EntryIndex));
		qm_card_order::CModel Candidate;
		Candidate.SetEntries(std::move(vCandidateEntries));
		MoveTClientMainCardsToAlternatingColumns(Candidate);
		if(!Candidate.Serialize(pSerialized, SerializedSize))
			return ETClientMainCardsMigrationResult::PERSIST_FAILED;

		// 发布已序列化的候选，避免再次分配或在正式模型上留下只迁移了一半的列。
		Model.SwapContent(Candidate);
		return ETClientMainCardsMigrationResult::MIGRATED;
	}
	catch(const std::bad_alloc &)
	{
		return ETClientMainCardsMigrationResult::PERSIST_FAILED;
	}
	catch(const std::length_error &)
	{
		return ETClientMainCardsMigrationResult::PERSIST_FAILED;
	}

	static const std::vector<SCardDefault> &DefaultsTable()
	{
		// 注册表行序就是默认阅读序：BuildDefaultEntries() 按此顺序做对称瀑布分配
		// （半宽卡进累计高度更矮的一列，全宽卡独占一行并重置两列高度）。
		// 加卡只加一行：不用再填列号/序号，两列均衡由算法维持。
		// clang-format off
		static const std::vector<SCardDefault> s_aDefaults = [] {
		std::vector<SCardDefault> Cards = {
			// === 栖梦侧栏模块 · qm:<key>（来源 s_aQmModuleDefaults + 数据债补录；行序即默认阅读序）===
			{"qm:chat_completion", "appearance-chat", false, "Chat completion appearance", "聊天补全外观 liaotian buquan waiguan 补全预览 聊天指令 命令 表情 配色 本地控制台 chat command emoji completion appearance preview local console palette", "Colors for chat command and emoji completion", nullptr, "deck:appearance-chat-settings"},
			{"qm:tooltip", "graphics-visual", false, "Tooltips", "提示 气泡 说明 字号 回弹 tooltip help font bounce qm_tooltip_font_size qm_tooltip_animation", "Appearance of help bubbles", nullptr, "deck:graphics-interaction"},
			{"qm:info", "visual", true, "QmClient", "qmclient info", "QmClient information and project links", "credits-qmclient", "deck:qmclient-contributors-community"},
			{"qm:appearance_preset", "graphics-visual", true, "Qm recommended appearance", "栖梦 推荐 预设 外观 字体 霞鹜文楷 lxgw wenkai font preset recommended appearance qm_custom_font qm_custom_font_cjk ui_color qm_ui_scale qm_ui_motion_level qm_gaussian_blur", "Preview and apply a fixed appearance preset"},
			{"qm:chat_bubble", "appearance-chat", false, "Chat bubble", "消息气泡 漫画 对白 QQ 糖果 渐变 云朵 聚集 散开 liaotian qipao chat bubble typing 预览 yulan 镜头缩放 suofang 持续时间 chixu 透明度 touming 字体大小 ziti 最大宽度 kuandu 垂直偏移 pianyi 圆角 yuanjiao", "Show chat messages above players"},
			{"qm:focus_mode", "visual", false, "Zen Mode", "禅模式 zhuanzhi moshi focus mode zen mode 隐藏 yincang hud 名字 mingzi 特效 texiao 计分板 jifenban 沉浸 chenjing 无干扰 wuganrao 聊天 liaotian chat 非必要UI visual", "Hide UI for focused gameplay"},
			{"qm:camera_view", "visual", false, "Camera view", "镜头 jingtou camera drift 漂移 piaoyi dynamic fov 动态视野 dongtai shiye 纵横比 zonghengbi aspect ratio preset 预设 yushe 自定义 zidinyi 视野视角 shijiao visual", "Adjust game camera and FOV settings"},
			{"qm:spectator_mode", "visual", false, Localizable("Spectate mode"), "观战模式 guanzhan moshi spectator freeview 自由视角 ziyou shijiao cinematic camera smooth 平滑 pinghua demo replay 回放 huifang", "Smooth the mouse-driven camera in live and demo free spectating"},
			{"qm:water_hammer", "appearance-name-plate", false, "?!Stuck keys!?", "水域 shuiyu 死亡 death 冻结 freeze 卡锤 kachui 锤子 chuizi hammer 卡钩 kagou 钩索 gousuo hook 按键 anjian 图标 tubiao 颜色 yanse held preinput teammate 同队 tongdui 高亮 gaoliang 变色 bianse visual", "Highlight held hammer and hook inputs while frozen"},
			{"deck:tee-glint", "tee-effects", false, Localizable("Sprite glint"), "glint outline bloom flow shell hollow particle extras cursor crosshair ninja hammer weapon blur hook chain 钩子 钩头 钩链 描边 外发光 光晕 泛光 流光 镂空 粒子 武器 准星 鼠标 忍者 刀光 拖影 动态模糊 高光 qm_glint", Localizable("Add outlines and glow to local weapons, particles and pointers")},
			{"qm:weapon_animation", "tee-effects", false, "Weapon animation", "武器动画 wuqi donghua weapon animation 切换武器动画 qiehuan wuqi donghua weapon switch animation 装填动画 zhuangtian donghua reload animation 概率 gailv probability 滑入 huaru 旋转 xuanzhuan visual", "Play a slide-in rotation animation when switching weapons"},
			{"deck:appearance-entity-render", "appearance-entity", false, "Entity layer rendering", "实体层自渲染 shiti ceng zixuanran 程序化 chengxuhua procedural 墙体填充 qiangti tianchong 墙体颜色 圆角 yuanjiao rounded 动效 dongxiao motion 传送颜色 边框颜色 光晕 呼吸脉冲 enamel qm_entity_render_style qm_entity_rounded_corners qm_entity_effect_ qm_entity_custom_outline_colors qm_entity_tele_color qm_entity_wall_alpha qm_entity_wall_color_solid qm_entity_wall_color_nohook", "Replace entity and wall textures with procedural fills and effects"},
			{"qm:entity_overlay", "appearance-entity", false, "Entity layer opacity", "实体层不透明度 shiti ceng butoumingdu 实体层调整 shiti ceng tiaozheng 实体层颜色 yanse 实体层叠加 diejia entity overlay 死亡透明度 siwang 冻结透明度 dongjie 冻结颜色 dongjie yanse freeze color tint 解冻透明度 jiedong 深度冻结 shendu dongjie 深度解冻 shendu jiedong 传送透明度 chuansong cp点透明度 cp checkpoint 开关透明度 kaiguan 叠层透明度 dieceng", "Adjust the opacity of entity overlays"},
			{"qm:collision_hitbox", "visual", false, "Collision hitbox", "碰撞箱模式 pengzhuangxiang moshi 碰撞体积可视化 pengzhuang tiji keshihua collision hitbox hitbox mode 显示碰撞 武器交互 危险边界 hazard border 角色检查点 character checkpoints 武器范围 weapon ranges 透明度 visual", "Show hazard borders, character check points and weapon ranges"},
			{"qm:streamer", "visual", false, "Streamer mode", "主播模式 zhubo moshi 直播 zhibo 隐私 yinsi 敏感词 minganci 屏蔽词 pingbici 反规避 fangui bi 非好友昵称改id feihaoyou nicheng id 非好友皮肤默认 pifu moren 计分板默认国旗 guoqi visual 直播隐藏路人", "Protect names and skins while streaming"},
			{"qm:gores_actor", "qm-gameplay", false, "Gores rescue and emoticons", "gores 演员 actor 掉水 diaoshui 落水 luoshui 自动表情 zidong biaoqing 表情id 求救 私信 队友 bbb rescue whisper emoticon function", "Whisper the nearest unfrozen teammate in Gores"},
			{"qm:gores", "qm-gameplay", false, "Gores", "gores kog king of gores 锤枪切换 chuichang qiehuan 自动切枪 zidong qieqiang 自动切锤 zidong qiechui gun hammer prevweapon fire 开火后切锤 kaihuo qiechui 拿到其他武器停用 快速输入 kuaisu shuru fast input 快速输入其他玩家 function", "Gores auto weapon switch"},
			{"qm:axiom_gores", "qm-gameplay", false, "Gores · Axiom", "axiom gores 服务器 fuwuqi 移动方块 yidongfangkuai 移动水 yidongshui 预测 yuce quad prediction 自动登录 zidong denglu 账号 zhanghao mima 官网 guanwang website login account password moving tiles", Localizable("Configure QmClient gameplay helpers")},
			{"qm:solo_split", "qm-gameplay", false, "Solo split", "单刷 danshua 单刷模式 danshua moshi 分队 fendui 分身 fenshen dummy 队伍 duiwu team 独立 duli 各自进队 gezi jindui 组队 zudui 自动锁队 zidong suodui lock 锁队 一键 yijian 单人 danren 刷图 shuatu solo 同步 tongbu 开局 kaiju function", "Split main and dummy into different teams for solo-run sync"},
			{"qm:better_scoreboard", "qm-tools", false, "Better scoreboard", "更好的计分板 genghao jifenban better scoreboard 计分板查分 chafen 计分板积分检查 jifenban jifen jiancha scoreboard point check 游玩时间 youwan shijian 累计小时 leiji xiaoshi playtime DDStats qm_scoreboard_playtime 显示死亡后计分板 死亡后显示计分板 siwang hou xianshi jifenban show scoreboard after death 滚动计分板 gundong jifenban fixed-size scoreboard rows mouse wheel 计分板筛选 jifenban shaixuan scoreboard filter 计分板Qm标识 qm biaoshi scoreboard badge function", "Scoreboard"},
			{"qm:mini_features", "qm-tools", false, "Mini features", "梦的小功能 meng xiaogongneng 粒子拖尾 lizi tuowei 远程粒子 yuancheng lizi 聊天框淡出 liaotian danchu 聊天指令补全 zhiling buquan 命令补全 mingling buquan command completion autocomplete qm_chat_command_completion 聊天表情补全 liaotian biaoqing buquan emoji completion qm_chat_emoji_completion 行内表情 hangnei biaoqing 词根替换 cigen tihuan 表情建议 biaoqing jianyi Tab inline emoji suggestions qm_chat_inline_emoji 表情选择 biaoqing xuanze 动画优化 donghua youhua 复读 fudu 锤人换皮 chuiren huanpi 随机表情 suiji biaoqing 连击 lianji combo 说话不弹表情 shuo hua biaoqing 本地彩虹名字 caihong mingzi 更新 gengxin 版本 banben 过旧 guojiu 提示 tishi outdated version warning 新版UI xinban ui settings page shezhi yemian 候选栏 houxuanlan 进程优先级 jincheng youxianji 协作制图 xiezuo zhitu 多人制图 duoren zhitu tune zone 区域着色 quyu zhaose 地图着色 ditu zhaose function", "Only what you can't imagine, nothing Dream can't do"},
			{"qm:self_kill_protection", "qm-gameplay", false, "Client-side self-kill protection", "自杀保护 zisha baohu 客户端侧自杀 kehu duan ce 自杀 kehuduan zisha 自杀开关 关闭自杀 kaiguan 开启自杀 自动开启 zidong kaiqi 自动拦截 开局 jukaishi 延迟 yanchi 分钟 fenzhong 自动 跑图 shuatu fangwuchu 防误触 拦截 lanjie K键 K jian kill 命令 mingling selfkill self kill protection client-side bind qm_self_kill_off qm_self_kill_on qm_self_kill_toggle qm_self_kill_enabled qm_self_kill_auto_delay qm_self_kill_mode qm_self_kill_press_count 连按 自定义次数 起点 怎么防止误按自杀键", "Opt-in protection for client-initiated self-kill, with optional auto-enable after joining a game"},
			{"qm:ime", "qm-social", false, "IME", "输入法 shurufa ime 候选栏 houxuanlan 新版输入法 xinban shurufa 自动管理 zidong guanli 背景 beijing 颜色 yanse 透明度 toumingdu 高斯模糊 gaosi mohu function", "Configure the IME candidate bar"},
			{"qm:jump_hint", "qm-gameplay", false, "Jump hint", "位置跳跃提示 tiaoyue tishi jump hint position edge jump color yanse 颜色 horizontal position shuiping weizhi vertical position chuizhi weizhi font size ziti function", "Customize the position jump hint"},
			{"qm:weapon_trajectory", "appearance-hook-collision", false, "Weapon trajectory", "武器辅助线 wuqi fuzhuxian weapon trajectory 弹道辅助线 dandao fuzhuxian 手枪辅助线 shouqiang fuzhuxian pistol guide line 预测忍者路径 yuce renzhe lujing predict ninja path 线宽 xian kuan 透明度 toumingdu 始终显示 shizhong xianshi 按键显示 anjian xianshi function 武器弹道辅助线", "Show grenade and laser trajectory preview"},
			{"qm:coords", "appearance-name-plate", false, "Coordinates", "显示坐标 xianshi zuobiao coords position 自己坐标 ziji 他人坐标 taren 显示x xianshi x 显示y xianshi y 对齐提示 duiqi tishi 严格对齐 yange duiqi hud", "Show coordinates above players"},
			{"qm:friend_notify", "qm-social", false, "Friend notify", "好友码 haoyouma friend code 导入 daoru 导出 daochu 备份 beifen 好友提醒 haoyou tixing 好友上线 shangxian 最近在线 zuijin zaixian 最后上号 shanghao DDStats 旁观优先 pangguan youxian spectator priority 自动刷新 zidong shuaxin 服务器列表 fuwuqi liebiao 刷新间隔 jiange 进图打招呼 jintu dazhaohu 大字显示 dazi xianshi function", "Friend online and join notifications"},
			{"qm:block_words", "qm-social", false, "Block words", "屏蔽词 pingbici block words 公共词库 gonggongciku public word filter 控制台显示 kongzhitai 启用列表 qiyong liebiao 按词长替换 cichang tihuan 多字符替换 duozifu tihuan function", "Chat word filtering"},
			{"qm:qiafen", "qm-social", false, "Auto reply", "恰分 邀请 私信 自动回复 zidong huifu 冷却 lengque dummy 分身 改名 gaiming 自动改名 zidong gaiming whisper qiafen function", "Status replies and Qiafen invitations"},
			{"qm:translate", "qm-social", false, "Translate", "翻译 fanyi translate 腾讯云 tengxunyun 智谱AI zhipuai 大模型 LLM 自动翻译 zidong fanyi 主动翻译 zhudong fanyi [ru] 目标语言 mubiao yuyan 端点 duandian endpoint 地域 diyu region secret id key api key 密钥 秘钥 凭证 glm-4.7-flash glm-4-flash 模型 model 中文跳过 zhongwen tiaoguo 服务器消息跳过 function 聊天翻译", "Chat translation settings"},
			{"qm:pie_menu", "qm-social", false, "Pie menu", "饼菜单 bingcaidan pie menu 启用 qiyong ui大小 daxiao 不透明度 butouming 检测距离 jiance juli 改名名单 gaiming mingdan 组队邀请 zu dui yao qing 加入队伍 jiaru duiwu 跟随 gensui follow server 查分 chafen points score 复制ID 复制名字 fuzhi mingzi copy name 颜色 yanse function 玩家快捷轮盘 玩家饼菜单", "Quick action menu for players"},
			{"qm:emoticons", "qm-social", false, "Emoticons", "表情 biaoqing 大表情 dabiaoqing 发射表情 fashe biaoqing 表情发射 launcher launch super emote 按键绑定 anjian bangding 他人显示 taren xianshi function", "Large emoticons and launched emoticons"},
			{"qm:map_upload", "qm-tools", false, "Map upload", "上传地图 shangchuan ditu 测图 cetu map upload test server function", "Upload a saved map to the public test server"},
			{"qm:steam", "general", false, "Steam integration", "Steam 启动 qidong 自动启动 zidong qidong 主窗口 zhuchuangkou 不启动游戏 buqidong youxi 游戏时长 shichang 统计 tongji 检测 jiance 路径 lujing 未安装 weianzhuang 手动 shoudong playtime function", "Automatically launch Steam when the client is started externally, so Steam can track your playtime", nullptr, "deck:general-client"},
			{"qm:hj_assist", "qm-gameplay", false, "HJ assist", "hj辅助 hj fuzhu 解冻辅助 jiedong fuzhu 自动取消旁观 quxiao pangguan 自动切换 qiehuan tee 自动关闭聊天 guanbi liaotian 水中旁观者 shuizhong pangguanzhe 虚化 xuhua 半透明 bantouming 透明度 toumingdu 暂停 zanting pause function", "Configure HJ unfreeze assistance"},
			{"qm:player_stats", "hud", false, "Player stats", "玩家统计 wanjia tongji player stats gores hud 显示统计 xianshi tongji 进服重置 jinfu chongzhi 地图进度 ditu jindu 灵动岛进度 lingdongdao jindu dynamic island progress 地图点状调试路径 dian zhuang tiaoshi lujing", "Player stats and info display"},
			{"qm:input_overlay", "hud", false, "Input overlay", "按键显示 anjian xianshi input overlay 按键叠加 anjian diejia 按键计数 anjian jishu 累计次数 leiji cishu 清零 qingling 大小 daxiao 不透明度 butouming 水平位置 shuiping weizhi 垂直位置 chuizhi weizhi hud", "Configure the input overlay display"},
			{"qm:hud_notifications", "hud", false, "HUD notification bar", "通知栏 tongzhi lan hud 通知栏 notification toast echo 系统提示 xitong tishi 黑名单 heimingdan 右侧 youce 动画 donghua 背景 beijing 文字 wenzi 启用 qiyong", "Show server prompts and Echo messages as popups"},
			{"qm:voice", "qm-social", false, "Voice", "语音 yuyin voice chat 麦克风 maikefeng mic 静音 jingyin 音量 yinliang 语音激活 vad 阈值 yuzhi 释放延迟 shifang yanchi 服务器 fuwuqi token 叠加层 diejiaceng 按住说话 ptt push to talk 全图收听 quantu 衰减 shuijian 距离 juli 半径 banjing 测试 ceshi 本地 bendi 回环 huihuan 设备 shebei 输入 shuru 左右声道定位 左右 zuoyou 声道 shengdao 立体声 stereo 高级 gaoji advanced hud 语音没有声音怎么办", "Voice chat settings and diagnostics"},
			{"qm:dummy_miniview", "hud", false, "Dummy mini view", "分身小窗 fenshen xiaochuang dummy mini view 预览 yulan 缩放 suofang 小窗大小 daxiao 离开视角 offscreen 自动显示 zidong xianshi hud", "Show a small view of the dummy"},
			{"qm:dynamic_island", "hud", false, "Dynamic island", "灵动岛 lld lingdongdao dynamic island hud 流光 liuguang 边缘 封面 配色 edge glow album cover 标识 图标 呼吸 logo qmclient qm_hud_island_logo qm_hud_island_glow qm_hud_island_glow_album qm_hud_island_glow_opacity 不透明度 butoumingdu 顶部 dingbu 背景 beijing 颜色 yanse 透明度 touming 黑底 heidi 原版 yuanban 默认 moren classic old style 始终显示歌名歌手 shizhong xianshi geming geshou song title artist always show qm_hud_island_always_show_track_details 系统媒体控制 xitong meiti kongzhi smtc media controls 歌曲信息 gequ xinxi 结算卡 通关结算 个人最佳 排名 完成进度 总分 qm_finish_summary", "Configure HUD island appearance"},
			{"qm:timers", "hud", false, Localizable("Timers"), "倒计时 钩子倒计时 开关倒计时 机关门倒计时 countdown timers", Localizable("Configure hook and switch countdowns")},
			// 歌词来源、显示与聊天发送开关共用独立歌词卡片。
			{"qm:lyrics", "hud", false, "Lyrics", "歌词 geci lyrics 哼歌 hengge humming qm_humming 唱歌 changge singing qm_singing qm_sing 双击歌词 shuangji geci 来源 laiyuan source 网易云 wangyi netease 汽水 qishui soda spotify 显示 xianshi 翻译 fanyi 单语 danyu 双语 shuangyu 原文 yuanwen 译文 yiwen 分离 fenli 附岛 fudao qm_lyrics_language qm_lyrics_separate_island qm_lyrics_community amll 社区 shequ 备用 beiyong 缓存 huancun community cache qqmusic hud 灵动岛歌词 世界歌词 逐字 渐显 流光 歌词配色 渐变 景深 星尘 world lyrics karaoke", "Configure the lyrics display"},
			{"qm:background_3d", "visual", false, "3D background", "3d背景 3d beijing background particles 粒子 lizi 方块 fangkuai cube 爱心 aixin heart 球体 qiuti sphere 金字塔 jinzita pyramid 钻石 zuanshi diamond 圆环 yuanhuan ring 星形 xingxing star 月牙 yueya crescent 混合 hunhe mixed 数量 shuliang 速度 sudu 尺寸 chicun 深度 shendu 透明度 touming 颜色 yanse 随机 suiji 自定义 zidingyi 辉光 huiguang 拖尾 tuowei trail 脉冲 maichong pulse 闪烁 shanshuo twinkle 推动 tuidong 碰撞 pengzhuang 淡入 danru 淡出 danchu hud", "Configure background 3D particle effects"},
			{"qm:gores_drown_board", "qm-gameplay", false, "Gores drown board", "Gores Kog 落水 luoshui 冻结 dongjie 死亡 siwang 排行 paixing 榜单 bangdan 队伍 duiwu Tee 透明度 toumingdu 人数 renshu hud", "Configure the Gores team drown board"},
			{"qm:nameplate_text", "hud", false, "Nameplate text", "nameplate text hud 名字 mingzi 名牌 mingpai 文字 wenzi", "Customize additional nameplate text", "appearance-name-plate", "deck:appearance-name-plate-text"}, // 旧模块入口继续定位到外观页的文字卡片。
			{"qm:laser", "visual", false, "Laser", "激光设置 jiguang laser 增强特效 zengqiang texiao 激光样式 jiguang yangshi 辉光强度 huiguang qiangdu 激光大小 daxiao 半透明 bantouming 圆角端点 yuanjiao duandian 脉冲速度 maichong sudu 脉冲幅度 maichong fudu visual", "Customize laser shape and effects", "appearance-laser", "deck:appearance-laser-enhanced"}, // 数据债：原无 tab 归属，B1 补 visual；功能由外观页承载
			{"qm:bind_editor", "controls", true, Localizable("Bind"), "控制 控制页 绑定 bangding bind keyboard 键盘 anjian 按键 mouse 鼠标 wheel 滚轮 modifier 修饰键 command 命令", Localizable("Configure keyboard, mouse, wheel, and modifier bindings"), "bind"},
			{"qm:bind_overview", "controls", true, Localizable("Bind overview"), "控制 控制页 绑定一览 bangding yilan bind overview 所有按键 suoyou anjian key bindings 键位列表 jianwei liebiao 分组展示 fenzu zhanshi 复制全部 fuzhi quanbu copy all", Localizable("Browse all key bindings grouped by function"), "bind"},
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS) || defined(CONF_PLATFORM_HARMONYOS)
			// 仅移动端注册：桌面端不会出现这张卡，也不能从桌面设置页切到观战端模式。
			{"qm:mobile_spectator_mode", "controls", false, Localizable("Mobile spectator client"), "手机 平板 移动端 观战端 观战模式 旁观 guanzhan pangguan spectator client mobile mode 自动进入观战 游戏操作 触控 qm_mobile_spectator_mode", Localizable("Treat this device as a spectator-only client: auto-join spectators, ignore gameplay input, and use the mobile spectator controls. Applies immediately.")},
#endif

			// === Tclient section（19）· tclient:<name>（id 不变；行序即两列默认阅读序）===
			{"tclient:visual-font-cursor", "graphics-visual", false, "Font cursor", "font cursor tclient visual", "Choose the menu font and cursor appearance", "graphics-visual", "tclient:font"},
			{"tclient:visual-nameplates", "appearance-name-plate", false, "Nameplates", "nameplates tclient visual", "Adjust player nameplate details and visibility", nullptr, "deck:appearance-name-plate-settings"},
			{"tclient:visual-effects", "tee-effects", false, "Visual effects", "visual effects tclient", "Tune additional world and player effects"},
			{"tclient:execute-on-join", "ddnet", false, "Execute on join", "execute on join tclient", "Run selected commands after joining a server", nullptr, "deck:ddnet-miscellaneous"},
			{"tclient:voting", "qm-tools", false, "Voting", "voting tclient", "Customize vote display and interaction"},
			{"tclient:auto-reply", "qm-social", false, "Auto reply", "auto reply tclient", "Define automatic chat reply rules", nullptr, "qm:qiafen"},
			{"tclient:player-indicator", "appearance-hud", false, "Player indicator", "player indicator tclient", "Highlight selected players in the game world"},
			{"tclient:pet", "tee-effects", false, "Pet", "pet tclient", "Configure the companion appearance and movement"},
			{"tclient:hud", "appearance-hud", false, "TClient HUD", "hud tclient", "Adjust TClient heads-up display elements"},
			{"tclient:tee-status-bar", "appearance-hud", false, "Tee status bar", "tee status bar tclient", "Build the status text shown above Tees"},
			{"tclient:tile-outlines", "appearance-entity", false, "Tile outlines", "tile outlines tclient 墙体轮廓 qiangti lunkuo 轮廓 lunkuo 描边 miaobian 轮廓宽度 可钩方块 不可钩方块 qm_outline qm_outline_alpha qm_outline_solid_alpha qm_outline_in_entities", "Show configurable outlines around map tiles"},
			{"tclient:ghost-tools", "ddnet", false, "Ghost tools", "ghost tools tclient", "Configure ghost recording and playback tools"},
			{"tclient:rainbow", "tee-effects", false, "Rainbow", "rainbow tclient", "Customize animated rainbow colors"},
			{"tclient:tee-trails", "tee-effects", false, "Tee Trails", "tee trails tclient", "Adjust trails rendered behind Tees"},
			{"tclient:background-draw", "qm-tools", false, "Background draw", "background draw tclient", "Control custom background drawing"},
			{"tclient:finish-name", "qm-tools", false, "Finish name", "finish name tclient", "Format player names after a finish"},
			// 拆分后的字体与光标卡片；保留旧 stable id 作为迁移兼容项。
			{"tclient:font", "graphics-visual", false, "Font", "font tclient visual 怎么更换客户端字体", "Choose the menu font and font weight"},
			{"tclient:cursor", "controls", false, "Visual: Cursor", "cursor tclient visual", "Configure the ingame cursor scale", nullptr, "deck:controls-mouse"},

			// === 设置 deck · deck:<page>-<card>（原无持久化；tab=归属页/子页，左右列由瀑布分配）===
			// 贡献者页分两个子页签（credits-qmclient / credits-links）；DDNet/TClient 署名卡并入友链，全卡半宽。
			{"deck:qmclient-contributors-community", "credits-qmclient", false, "QmClient Community", "community links qmclient", "Find QmClient communities and project links"},
			{"deck:qmclient-contributors-title", "credits-qmclient", false, Localizable("Player titles"), "玩家头衔 头衔显示 头衔样式 头衔大小 星轨 title display title style sponsor title code authentication nickname redeem chat platinum fluid 赞助头衔 兑换 绑定 昵称 发言 柔光 铂金 流体 液体", Localizable("Redeem your code and customize your title")},
			{"deck:qmclient-contributors-sponsors", "credits-qmclient", false, "Sponsor support", "sponsor support qmclient", "View the people supporting QmClient development"},
			{"deck:credits-friend-links", "credits-links", false, "Friend links", "friend links ddnet workshop website qmclient homepage axiom teeworlds community", "Project and community websites"},
			{"deck:qmclient-contributors-ddnet", "credits-links", false, "DDNet", "ddnet contributors credits ddrace ddnet staff ddnet releases", "DDNet contributors and staff credits"},
			{"deck:tclient-info-developers", "credits-links", false, "TClient Developers", "tclient developers links discord website github support tater sollybunny pebox teero chillerdragon", "View the developers, contributors, and project links"},
			{"deck:global-search-input", "global-search", true, "Feature Search", "global search feature cards", "Search settings by title, feature, or keyword"},
			{"deck:global-search-results", "global-search", true, "Search", "global search result cards", "Open a matching settings card directly"},
			{"deck:general-game", "general", false, Localizable("Game"), "general game camera weapon 动态镜头 dongtai jingtou 平滑 pinghua 拾取切枪 shiqu qieqiang 弹药 danyao", "Configure camera, weapon, and gameplay defaults"},
			{"deck:general-language", "general", false, Localizable("Language"), "general language localization 语言 yuyan 中文 zhongwen 英文 yingwen", "Choose the language used by the client"},
			{"deck:general-client", "general", false, Localizable("Client"), "general client theme steam 主菜单 zhucaidan 跳过主菜单 tiaoguo 主题 zhuti 主题目录 zhuti mulu 刷新 shuaxin", "Manage client theme and menu preferences"},
			{"deck:general-update", "general", false, Localizable("Update"), "update channel auto check auto download auto restart install on exit stable preview source mirror github proxy 更新 更新通道 自动检查 自动下载 自动重启 退出安装 退出时自动更新 版本 检查更新 下载源 官方 镜像 代理 系统代理", "Check for updates"},
			{"deck:general-recording", "general", false, Localizable("Demo"), "general demo screenshot video directory path csv recording 自动录像 zidong luxiang 回放保存目录 路径 截图 jietu 视频导出 计分板 jifenban 导出 daochu 录制回放", "Automate demos, screenshots, and match exports"},
			{"deck:tclient-info-files", "general", false, "Config Files", "config files settings saves directory identities profiles war list chat binds 配置文件 peizhi wenjian 设置文件 存档密码文件 配置目录 个人身份 配置方案 peizhi fangan 战争列表 zhanzheng liebiao 聊天绑定 liaotian bangding Export configuration package 导出配置包", "Open QmClient configuration file locations"},
			{"deck:player-identity", "player", false, Localizable("Player"), "player dummy name clan identity", "Edit player and dummy identity information", nullptr, "deck:tee-identity"},
			{"deck:player-country", "player", false, Localizable("Choose country flag"), "player dummy country flag", "Select the country flag for each player", nullptr, "deck:tee-identity"},
			{"deck:tee-identity", "tee", true, "Player preview", "tee player dummy identity preview colors eyes name clan 本体 分身 配色 表情 怎么给皮肤调色", "Preview player and dummy appearance"},
			{"deck:tee-skin-options", "tee", false, "Skin options", "tee skin download options metadata", "Configure skin downloads and prefixes"},
			{"deck:tee-skin-list", "tee", true, "Skin search", "tee skins search filter list favorite recent 最近 使用 皮肤 收藏", "Search, filter, and manage skins"},
			{"deck:tee-skin-queue", "tee", false, "Skin queue", "tee skin queue rotation random preset interval", "Manage the skin rotation queue"},
			{"deck:tee-glow", "tee", false, "Team tee glow", "tee team glow color rainbow spectate 队伍 外发光 光晕 光环 组队 强度 大小", "Color tee outlines by team for spectating"},
			{"qm:skin_appearance", "tee", false, "Tee appearance", "Tee外观 tee waiguan 皮肤描边 pifu miaobian skin outline 边缘 bianyuan 颜色 yanse 粗细 cuxi 透明度 toumingdu 锤中偷皮 chuizhong toupi hammer skin steal 胖皮肤 fat skins DDFat 皮肤前缀 skin prefix santa kitty 落水预览 drown water freeze visual", "Configure Tee appearance and skins"},
			{"qm:skin_transition", "tee", false, "Skin animation", "皮肤动画 pifu donghua skin transition animation 换皮 huanpi 动画 donghua 类型 leixing 范围 fanwei 时长 shichang 缓动 huandong 强度 qiangdu", "Plays an animation whenever your skin changes, including skins stolen with the hammer."},
			{"deck:tee7-editor", "tee7", true, "Skin", "tee sixup skin editor", "Edit individual Tee 7 skin parts"},
			{"deck:graphics-display", "graphics", false, Localizable("Graphics display"), "graphics display monitor window refresh rate update rate fps frame limit 刷新率 更新频率 帧率 客户端刷新率 省电 shengdian 调试图表 debug graph panel opacity 面板不透明度 性能曲线", "Window and monitor"},
			// 图像页「视觉效果」子页签：原来一张「视觉」卡拆成形状/外观与全局主题两张，
			// 拆完每张的行数都在一屏内，不再需要「个性调整」折叠。
			{"deck:graphics-card-effects", "graphics-visual", false, Localizable("Card effects"), "graphics card effects card background border color rainbow title 卡片效果 卡片背景 卡片边框 彩虹标题 显示边框", "Background, border and title effects of the settings cards"},
			{"deck:graphics-theme", "graphics-visual", false, Localizable("Interface theme"), "graphics interface theme surface accent selected item button background input background dropdown list background secondary menu background text color mode white black rainbow custom blur focus glow input halo corner curve curvature capsule ends silky plain apple segments radius 界面主题 界面表面 强调色 选中项 控件背景 弹层背景 文本颜色模式 白色 黑色 彩虹色 自定义 模糊模式 聚焦光晕 输入框光晕 圆角曲线 圆角曲率 胶囊端头 苹果胶囊 端部强度", "Shape, colors and text shared by the whole interface"},
			{"deck:graphics-icons", "graphics-visual", false, Localizable("Icons"), "graphics UI icon color white black weight regular bold phosphor", "Configure UI icon appearance"},
			{"deck:graphics-modes", "graphics", false, Localizable("Display modes"), "display modes graphics resolutions", "Available resolutions"},
			{"deck:graphics-interaction", "graphics-visual", false, Localizable("Interface animations"), "interface ui motion animations focus rainbow", "Motion and focus feedback"},
			{"deck:sound-toggle", "sound", false, "Sound", "sound toggle audio", "Enable audio output and choose a device"},
			{"deck:sound-volume", "sound", false, "Volume", "volume sound audio", "Balance master, music, and game volume"},
			{"deck:sound-audio-pack", "sound", false, "Audio packs", "audio pack audio packs sound", "Browse and activate custom audio packs"},
			{"deck:ddnet-demo", "ddnet", false, "Demo", "demo ddnet", "Configure DDNet demo recording behavior"},
			{"deck:ddnet-gameplay", "ddnet", false, "Gameplay", "gameplay ddnet", "Adjust DDNet gameplay indicators and assists"},
			{"deck:ddnet-background", "ddnet", false, "Background", "background ddnet", "Choose the menu map and background colors"},
			{"deck:ddnet-miscellaneous", "ddnet", false, "Miscellaneous", "miscellaneous ddnet", "Configure remaining DDNet client preferences"},
			// DDNet 页「网络补偿」子页签：客户端预测主卡 + 从 TClient 页迁来的三张预测/延迟补偿卡。
			// 卡片 id 与实现不随页面搬家改名（迁移只改归属页），行序即该子页签的默认阅读序。
			{"deck:ddnet-prediction", "ddnet-prediction", false, "Client prediction", "client prediction prediction antiping latency compensation margin redundancy qos 优先游戏流量 wangluo youxian dscp 客户端预测 预测 网络补偿 延迟补偿 预测余量 预测事件 上行冗余 最大包份数 其他玩家", "Client-side prediction and latency compensation"},
			{"tclient:input", "ddnet-prediction", false, "Input", "input tclient 输入 快速输入 子 tick 瞄准 输入量", "Configure input helpers and cursor behavior"},
			{"tclient:anti-latency-tools", "ddnet-prediction", false, "Anti latency tools", "anti latency tools tclient 延迟补偿工具 冻结预测 解冻 延迟", "Control latency compensation tools"},
			{"tclient:improved-anti-ping", "ddnet-prediction", false, "Improved anti ping", "improved anti ping tclient 改进版延迟补偿 平滑算法 稳定方向 不确定性 Gores", "Fine-tune improved anti-ping prediction"},
			{"deck:tclient-bind-wheel-editor", "tclient-bind-wheel", false, "Bind Menus", "bind menu wheel panel identity chat custom assets preset skin tclient 绑定菜单 轮盘 面板 身份 语录 自定义 资源 贴图 皮肤 预设 绑定轮盘", "Configure identity, chat, assets, and custom bind menus"},
			{"deck:tclient-bind-wheel-preview", "tclient-bind-wheel", false, "Preview", "preview bind menu wheel panel tclient", "Preview the bind menu layout and entries"},
			{"deck:tclient-bind-wheel-practice", "tclient-bind-wheel", false, Localizable("Practice HUD"), "practice hud menu fast practice bind wheel trigger key options include exclude 练习 快速练习 练习模式 菜单 HUD 触发键 选项池", "Bind rescue, checkpoint, restart, teleport, recording, and practice-menu actions"},
			{"deck:tclient-status-bar-settings", "tclient-status-bar", false, "Status Bar", "status bar tclient", "Adjust status bar position and text style"},
			{"deck:tclient-status-bar-preview", "tclient-status-bar", false, "Preview", "preview status bar tclient", "Preview the composed status bar output"},
			{"deck:tclient-chat-binds-kaomoji", "tclient-chat-binds", false, "Kaomoji", "chat binds kaomoji tclient", "Manage kaomoji chat shortcuts", nullptr, "deck:tclient-bind-wheel-editor"},
			{"deck:tclient-chat-binds-warlist", "tclient-chat-binds", false, "Warlist", "chat binds warlist tclient", "Manage hostile-list chat shortcuts", nullptr, "deck:tclient-bind-wheel-editor"},
			{"deck:tclient-chat-binds-other", "tclient-chat-binds", false, "Other", "chat binds other tclient", "Manage additional custom chat shortcuts", nullptr, "deck:tclient-bind-wheel-editor"},
			{"deck:tclient-warlist", "tclient-warlist", true, "War List", "enemy hostile war list entries groups players settings tclient", "Manage hostile players, groups, and display rules"},
			{"deck:tclient-profiles", "tclient-profiles", true, "Personal identities", "profiles save load delete name identity chat assets bind menu 配置 个人身份 身份 昵称 语录 资源 菜单 Apply to main tee Apply to dummy tee Bind to main tee Bind to dummy tee 应用到本体 应用到分身 绑定到本体 绑定到分身", "Manage personal identities and add identity entries to bind menus"},
			{"deck:tclient-configs-actions", "controls-configs", true, "Configuration", "configs changes filters variables values reset", "Review and reset changed configuration values"},
			{"deck:appearance-hud-main", "appearance-hud", false, "HUD", "appearance hud main", "Configure health, ammo, timer, and race HUD"},
			{"deck:appearance-hud-ddrace", "appearance-hud", false, "DDRace HUD", "appearance ddrace hud 客户端ID", "Adjust DDRace-specific HUD indicators"},
			{"deck:appearance-scoreboard", "appearance-hud", false, "Scoreboard", "appearance scoreboard colors authed same clan friend friends list 计分板 颜色 好友 战队", "Scoreboard row colors"},
			{"qm:bind_status_hud", "appearance-hud", false, "DDRace HUD Pro", "bind status hud 分身状态 fenshen zhuangtai 卡键 kajian 锤子 chuizi 分身控制 fenshen kongzhi 分身同步 fenshen tongbu 同步 tongbu ddrace hud pro", "Dummy key/hammer/control/copy status switches", nullptr, "deck:appearance-hud-ddrace"},
			{"deck:appearance-chat-settings", "appearance-chat", false, "Chat", "appearance chat settings", "Configure chat position, size, and visibility"},
			{"deck:appearance-chat-messages", "appearance-chat", false, "Messages", "appearance chat messages colors gradient linear radial angular reflected diamond 渐变 聊天 配色 jianbian liaotian peise", "Style chat names, text, and message colors"},
			{"deck:appearance-chat-preview", "appearance-chat", false, "Preview", "appearance chat preview", "Preview the current chat appearance"},
			{"deck:appearance-name-plate-settings", "appearance-name-plate", false, "Name Plate", "appearance name plate settings visibility clan friend client id 昵称 显示 战队 好友 客户端 nicheng", "Configure nameplate text, badges, and visibility"},
			{"deck:appearance-name-plate-text", "appearance-name-plate", false, Localizable("Nameplate text"), "appearance nameplate text effects border gradient rainbow glow lod 名牌文字 描边 渐变 彩虹 辉光 特效 mingpai wenzi", "Customize additional nameplate text"},
			{"deck:appearance-name-plate-hook-strength", "appearance-name-plate", false, Localizable("Hook Strength"), "appearance nameplate hook strength strong weak 钩子强度 强钩 弱钩 gouzi qiangdu", "Show hook strength icon indicator"},
			{"deck:appearance-name-plate-key-presses", "appearance-name-plate", false, Localizable("Key Presses"), "appearance nameplate key presses direction 按键显示 按键指示 anjian", "Show players' key presses"},
			{"deck:appearance-name-plate-preview", "appearance-name-plate", false, "Preview", "appearance name plate preview", "Preview player and dummy nameplates"},
			{"deck:appearance-hook-collision-main", "appearance-hook-collision", false, "Hook collision line", "appearance hook collision line", "Configure hook range and collision guide lines"},
			{"deck:appearance-hook-collision-preview", "appearance-hook-collision", false, "Preview", "appearance hook collision preview", "Preview hook collision colors and line styles"},
			{"deck:appearance-info-messages", "appearance-hud", false, "Info Messages", "appearance info messages", "Style kill, finish, and system messages"},
			{"deck:appearance-laser-enhanced", "appearance-laser", false, "Laser settings", "appearance laser enhanced settings", "Configure laser shape, glow, and animation"},
			{"deck:appearance-laser-colors", "appearance-laser", false, "Laser colors", "appearance laser colors weapons entities", "Choose colors for weapons and entity lasers"},
			{"deck:appearance-laser-preview", "appearance-laser", false, "Preview", "appearance laser preview", "Preview laser bodies, outlines, and impacts"},
			{"deck:appearance-entity-preview", "appearance-entity", false, Localizable("Entity layer preview"), "appearance entity layer preview walls freeze unfreeze death teleporter", "Preview procedural walls and entity tiles with the current appearance settings"},
			{"deck:controls-mouse", "controls", false, "Mouse", "控制 控制页 controls mouse sensitivity 鼠标 鼠标灵敏度 光标 八角定位", "Adjust mouse sensitivity and cursor limits"},
			{"deck:controls-controller", "controls", false, "Controller", "控制 控制页 controls controller joystick 手柄 摇杆", "Enable and calibrate controller input"},
			{"qm:key_binds", "controls", false, "Key binds", "控制 控制页 键位 按键绑定 anjian bangding bind 快捷键 kuaijiejian 常用绑定 changyong bangding controls", "Common key bindings"},
			{"deck:controls-movement", "controls", false, "Movement", "控制 控制页 移动 跳跃 钩索 开火 键位 controls movement binds", "Bind movement, jump, hook, and fire actions"},
			{"deck:controls-weapon", "controls", false, "Weapon", "控制 控制页 武器 切枪 键位 controls weapon binds 武器辅助线 fuzhuxian 武器弹道辅助线", "Bind weapon selection and switching actions"},
			{"deck:controls-voting", "controls", false, "Voting", "控制 控制页 投票 键位 controls voting binds", "Bind voting and server browser actions", nullptr, "deck:controls-miscellaneous"},
			{"deck:controls-chat", "controls", false, "Chat", "控制 控制页 聊天 键位 controls chat binds", "Bind chat, team chat, and history actions"},
			{"deck:controls-dummy", "controls", false, "Dummy", "控制 控制页 分身 键位 controls dummy binds", "Bind dummy control and copy actions"},
			{"deck:controls-miscellaneous", "controls", false, "Miscellaneous", "控制 控制页 杂项 键位 controls miscellaneous binds active disconnect 主动断开 zhudong duankai 异常断开 yichang duankai timeout disconnect qm_timeout_disconnect 计分板怎么呼出鼠标 旁观模式按键", "Bind scoreboard, emote, and console actions"},
			{"deck:controls-fast-practice", "controls", false, "Fast practice", "controls 快速练习 kuaisu lianxi fast practice 分支世界 fenzhi shijie branch world 练习模式 单图练习 练习场 主世界影子 zhushijie yingzi main world ghost 影子透明度 yingzi toumingdu opacity 计时 jishi timer 用时 yongshi qm_fast_practice_show_main_world qm_fast_practice_main_world_alpha qm_fast_practice_timer qm_duo_practice_auto_rescue 双人练习 双冻 自动救援 自动/r 练习绑定 lianxi bangding practice binds 救援 jiuyuan rescue 检查点 jianchadian checkpoint 重生点 chongshengdian respawn 重开 chongkai restart 传送 chuansong teleport 录制 luzhi record 快捷菜单 kuaijie caidan practice menu", "Bind rescue, checkpoint, restart, teleport, recording, and practice-menu actions"},
			{"deck:controls-bind-menu", "controls", false, "Bind Menus", "控制 控制页 绑定菜单 轮盘 bindmenu +bindmenu identity chat assets custom practice hud menu 练习 快速练习 触发键 身份 聊天 资源 自定义", "Bind keys to open bind menus"},
			{"deck:controls-qm-modes", "controls", false, "QmClient", "控制 控制页 栖梦 模式 qm_solo_split qm_focus_mode qm_gores qm_self_kill qm_show_others_ghosts bg_draw 单刷 禅模式 gores 自杀保护 影子 鼠标绘制", "Bind QmClient mode toggles and feature shortcuts"},
			{"deck:controls-custom", "controls", false, "Custom", "控制 控制页 自定义 键位 controls custom binds", "Review and edit custom key bindings"},
		};
			// clang-format on
			return Cards;
		}();
		return s_aDefaults;
	}

	const std::vector<SCardDefault> &Defaults()
	{
		return DefaultsTable();
	}

	const SCardDefault *FindByStableId(const char *pStableId)
	{
		if(pStableId == nullptr)
			return nullptr;
		const auto &vDefaults = DefaultsTable();
		const auto Id = [&](size_t Index) -> std::string_view { return vDefaults[Index].m_pStableId; };
		static const CQmStableIdIndex<512> s_Index(vDefaults.size(), Id);
		return s_Index.Find(pStableId, vDefaults, Id);
	}

	const char *ResolveDescriptionKey(const SCardDefault &Default)
	{
		if(Default.m_pDescription != nullptr && Default.m_pDescription[0] != '\0')
			return Default.m_pDescription;
		const char *pTab = Default.m_pDefaultTab;
		if(pTab == nullptr)
			return Localizable("Configure these settings");
		if(str_comp(pTab, "visual") == 0)
			return Localizable("Customize QmClient visuals and effects");
		if(str_comp(pTab, "function") == 0)
			return Localizable("Configure QmClient gameplay helpers");
		if(str_comp(pTab, "hud") == 0)
			return Localizable("Configure QmClient HUD elements");
		if(str_comp(pTab, "general") == 0)
			return Localizable("Configure game and client preferences");
		if(str_comp(pTab, "player") == 0)
			return Localizable("Configure player identity and country");
		if(str_comp(pTab, "tee") == 0 || str_comp(pTab, "tee7") == 0)
			return Localizable("Configure Tee appearance and skins");
		if(str_comp(pTab, "graphics") == 0)
			return Localizable("Configure display and rendering");
		if(str_comp(pTab, "graphics-visual") == 0)
			return Localizable("Configure interface shape, theme, icons and animations");
		if(str_comp(pTab, "sound") == 0)
			return Localizable("Configure sound and audio packs");
		if(str_comp(pTab, "ddnet") == 0)
			return Localizable("Configure DDNet gameplay preferences");
		if(str_comp(pTab, "ddnet-prediction") == 0)
			return Localizable("Configure client-side prediction and latency compensation");
		if(str_comp(pTab, "controls") == 0)
			return Localizable("Configure controls and key bindings");
		if(str_startswith(pTab, "appearance-") != nullptr)
			return Localizable("Customize interface appearance and previews");
		if(str_comp(pTab, "tclient") == 0 || str_startswith(pTab, "tclient-") != nullptr)
			return Localizable("Configure TClient tools and profiles");
		if(str_comp(pTab, "qmclient-contributors") == 0)
			return Localizable("QmClient community and project information");
		if(str_comp(pTab, "global-search") == 0)
			return Localizable("Search and navigate settings");
		return Localizable("Configure these settings");
	}

	const char *ResolveLocalizedDescription(const SCardDefault &Default)
	{
		return Localize(ResolveDescriptionKey(Default));
	}

	const char *ResolveLocalizedDescription(const char *pStableId)
	{
		const SCardDefault *pDefault = FindByStableId(pStableId);
		return pDefault != nullptr ? ResolveLocalizedDescription(*pDefault) : nullptr;
	}

	namespace
	{
		constexpr int SEARCH_MAX_MATCHES = 3;
		// 字段权重只影响排序：标题精确命中 > 关键词 > 设置标签 > 配置名 > 描述 > 别名。
		constexpr int SEARCH_WEIGHT_TITLE = 20;
		constexpr int SEARCH_WEIGHT_KEYWORDS = 12;
		constexpr int SEARCH_WEIGHT_LABEL = 10;
		constexpr int SEARCH_WEIGHT_CONFIG = 8;
		constexpr int SEARCH_WEIGHT_DESCRIPTION = 6;
		constexpr int SEARCH_WEIGHT_ALIAS = 5;

		// 空格、制表符与全角空格分隔查询词；每个词都必须命中同一张卡片的任一字段。
		std::vector<std::string> SplitSearchQuery(const char *pQuery)
		{
			std::vector<std::string> vTokens;
			std::string Token;
			const auto Flush = [&]() {
				if(!Token.empty())
				{
					vTokens.push_back(Token);
					Token.clear();
				}
			};
			for(const char *p = pQuery; p != nullptr && p[0] != '\0';)
			{
				const unsigned char c = (unsigned char)p[0];
				if(c == ' ' || c == '\t' || c == '\n' || c == '\r')
				{
					Flush();
					++p;
					continue;
				}
				if(c == 0xE3 && (unsigned char)p[1] == 0x80 && (unsigned char)p[2] == 0x80)
				{
					Flush();
					p += 3;
					continue;
				}
				Token.push_back(*p);
				++p;
			}
			Flush();
			return vTokens;
		}

		constexpr size_t SEARCH_MAX_FUZZY_TOKEN = 24;

		bool IsFuzzyWordCharacter(int Code)
		{
			return (Code >= 'a' && Code <= 'z') || (Code >= 0x3400 && Code <= 0x4dbf) || (Code >= 0x4e00 && Code <= 0x9fff);
		}

		bool HasSearchStem(const std::string &Text)
		{
			for(const char *p = Text.c_str(); *p != '\0';)
			{
				const int Code = str_utf8_tolower_codepoint(str_utf8_decode(&p));
				if(qm_settings_search::IsSearchParticle(Code))
					continue;
				if(IsFuzzyWordCharacter(Code) || (Code >= '0' && Code <= '9'))
					return true;
			}
			return false;
		}

		std::vector<std::string> BuildParticleStrippedTokens(const std::vector<std::string> &vTokens)
		{
			std::vector<std::string> vStripped;
			vStripped.reserve(vTokens.size());
			bool Changed = false;
			for(const std::string &Token : vTokens)
			{
				std::string Stripped = qm_settings_search::StripSearchParticles(Token);
				if(Stripped != Token)
				{
					Changed = true;
					if(!HasSearchStem(Stripped))
						return vTokens;
				}
				vStripped.push_back(std::move(Stripped));
			}
			return Changed ? vStripped : vTokens;
		}

		struct SFuzzySearchToken
		{
			std::array<int, SEARCH_MAX_FUZZY_TOKEN> m_aCharacters{};
			size_t m_Length = 0;

			explicit SFuzzySearchToken(const char *pLowerToken)
			{
				while(*pLowerToken != '\0')
				{
					const int Code = str_utf8_decode(&pLowerToken);
					if(m_Length == m_aCharacters.size() || !IsFuzzyWordCharacter(Code))
					{
						m_Length = 0;
						return;
					}
					m_aCharacters[m_Length++] = Code;
				}
				// 单字、短缩写、数字和配置名继续按原有精确匹配规则搜索。
				if(m_Length < 4)
					m_Length = 0;
			}
		};

		bool MatchesWithOneEdit(std::span<const int> Longer, std::span<const int> Shorter)
		{
			if(Longer.size() < Shorter.size())
				std::swap(Longer, Shorter);
			if(Longer.size() - Shorter.size() > 1)
				return false;
			const auto [FirstLeft, FirstRight] = std::mismatch(Longer.begin(), Longer.end(), Shorter.begin(), Shorter.end());
			if(Longer.size() != Shorter.size())
				return std::equal(FirstLeft + 1, Longer.end(), FirstRight, Shorter.end());
			if(FirstLeft == Longer.end() || std::equal(FirstLeft + 1, Longer.end(), FirstRight + 1, Shorter.end()))
				return true;
			return Longer.end() - FirstLeft >= 2 && *FirstLeft == FirstRight[1] && FirstLeft[1] == *FirstRight &&
			       std::equal(FirstLeft + 2, Longer.end(), FirstRight + 2, Shorter.end());
		}

		bool FuzzyWordMatch(const char *pText, const SFuzzySearchToken &Token)
		{
			std::array<int, SEARCH_MAX_FUZZY_TOKEN + 1> aWord;
			size_t Length = 0;
			while(true)
			{
				const int Code = str_utf8_tolower_codepoint(str_utf8_decode(&pText));
				if(IsFuzzyWordCharacter(Code))
				{
					if(Length < aWord.size())
						aWord[Length] = Code;
					++Length;
					continue;
				}
				if(Length >= Token.m_Length - 1 && Length <= Token.m_Length + 1 &&
					MatchesWithOneEdit({aWord.data(), Length}, {Token.m_aCharacters.data(), Token.m_Length}))
					return true;
				if(Code == 0)
					return false;
				Length = 0;
			}
		}

		constexpr size_t SEARCH_MAX_MATCH_KEYS = 8;
		// 长帮助句不是可绘制行：仍参与卡片打分，但不塞进命中列表/定位键。
		constexpr int SEARCH_MAX_MATCH_TEXT = 80;

		int SearchMatchScore(const char *pText, const std::string &Token, int Weight, const SFuzzySearchToken *pFuzzyToken)
		{
			if(pText == nullptr || pText[0] == '\0')
				return 0;
			const char *pMatchEnd = nullptr;
			const char *pMatch = str_utf8_find_nocase(pText, Token.c_str(), &pMatchEnd);
			if(pMatch != nullptr)
				return pMatch == pText && pMatchEnd[0] == '\0' ? Weight * 2 : Weight;
			if(pFuzzyToken != nullptr &&
				(Weight != SEARCH_WEIGHT_LABEL || str_length(pText) <= SEARCH_MAX_MATCH_TEXT) && FuzzyWordMatch(pText, *pFuzzyToken))
				return Weight / 5;
			return 0;
		}

		void AddSearchKey(std::vector<std::string> &vKeys, const char *pText)
		{
			if(pText == nullptr || pText[0] == '\0' || vKeys.size() >= SEARCH_MAX_MATCH_KEYS)
				return;
			if(std::any_of(vKeys.begin(), vKeys.end(), [pText](const std::string &Existing) { return Existing == pText; }))
				return;
			vKeys.emplace_back(pText);
		}

		void AddSearchMatch(std::vector<std::string> &vMatches, const char *pText)
		{
			if(pText == nullptr || pText[0] == '\0' || vMatches.size() >= SEARCH_MAX_MATCHES)
				return;
			if(std::any_of(vMatches.begin(), vMatches.end(), [pText](const std::string &Existing) { return Existing == pText; }))
				return;
			vMatches.emplace_back(pText);
		}
	}

	SCardNavigationTarget ResolveCardNavigationTarget(const SCardDefault &Default, const qm_card_order::CModel &Model, bool Sixup)
	{
		const int StateIndex = Default.m_pStableId != nullptr ? Model.FindByStableId(Default.m_pStableId) : -1;
		const char *pCurrentTab = StateIndex >= 0 ? Model.Entry(StateIndex).m_pDefaultTab : nullptr;
		if(pCurrentTab == nullptr)
			pCurrentTab = Default.m_pDefaultTab;
		// 没有 deck 渲染器的条目把功能放在别处：按声明的目标跳转，
		// 否则会落在自己那个空 tab 上（搜索可见但点了没反应）。
		// 指向另一张卡（别名入口）时跟随该卡在用户布局里的保存位置，
		// 用户把承载卡拖到别的 tab 后仍能定位；只声明子页签目标
		// （控制页的 Bind 子页签）时保持声明值，否则会被卡片自身归属覆盖。
		if(Default.m_pNavigationTab != nullptr || Default.m_pNavigationStableId != nullptr)
		{
			const char *pStableId = Default.m_pNavigationStableId != nullptr ? Default.m_pNavigationStableId : Default.m_pStableId;
			// 两种协议共用身份字段，旧玩家卡跳转到当前协议的 Tee 编辑器。
			if(Sixup && Default.m_pNavigationStableId != nullptr && str_comp(Default.m_pNavigationStableId, "deck:tee-identity") == 0)
				pStableId = "deck:tee7-editor";
			const int TargetIndex = pStableId != nullptr ? Model.FindByStableId(pStableId) : -1;
			const char *pTab = Default.m_pNavigationTab != nullptr ? Default.m_pNavigationTab : pCurrentTab;
			if(Default.m_pNavigationStableId != nullptr)
			{
				if(TargetIndex >= 0 && Model.Entry(TargetIndex).m_pDefaultTab != nullptr)
					pTab = Model.Entry(TargetIndex).m_pDefaultTab;
				else if(const auto *pTarget = FindByStableId(pStableId); pTarget != nullptr && pTarget->m_pDefaultTab != nullptr)
					pTab = pTarget->m_pDefaultTab;
			}
			return {pTab, pStableId};
		}
		return {pCurrentTab, Default.m_pStableId};
	}

	std::string LowerUtf8(const char *pText)
	{
		std::string Lower;
		if(pText == nullptr)
			return Lower;
		while(*pText != '\0')
		{
			const int Code = str_utf8_tolower_codepoint(str_utf8_decode(&pText));
			char aBuffer[8];
			const int Length = str_utf8_encode(aBuffer, Code);
			if(Length > 0)
				Lower.append(aBuffer, Length);
		}
		return Lower;
	}

	void AppendLowerUtf8(std::string &Out, const char *pText)
	{
		if(pText == nullptr || pText[0] == '\0')
			return;
		Out += LowerUtf8(pText);
		Out.push_back('\n');
	}

	// 每张卡的检索文本预折叠为小写：查询词先在大字符串里做一次子串预筛，
	// 不命中就连 Localize 和逐字段打分都省掉。语言文件变化时整体重建。
	const std::vector<std::string> &SearchHaystacks()
	{
		static std::vector<std::string> s_vHaystacks;
		static std::string s_Language;
		static size_t s_LanguageCount = 0;
		const std::vector<SCardDefault> &vDefaults = DefaultsTable();
		const char *pLanguage = g_Config.m_ClLanguagefile;
		std::string Language = pLanguage != nullptr ? pLanguage : "";
		const size_t LanguageCount = g_Localization.Languages().size();
		if(s_Language == Language && s_LanguageCount == LanguageCount && s_vHaystacks.size() == vDefaults.size())
			return s_vHaystacks;

		std::vector<std::string> vHaystacks(vDefaults.size());
		for(size_t CardIndex = 0; CardIndex < vDefaults.size(); ++CardIndex)
		{
			const SCardDefault &Default = vDefaults[CardIndex];
			const qm_card_registry::SCardSettingSearch *pSettings = nullptr;
			size_t SettingCount = 0;
			qm_card_catalog::FindSearchMetadata(Default.m_pStableId, &pSettings, &SettingCount);
			std::string &Haystack = vHaystacks[CardIndex];
			AppendLowerUtf8(Haystack, Default.m_pTitle);
			AppendLowerUtf8(Haystack, Default.m_pTitle != nullptr ? Localize(Default.m_pTitle) : nullptr);
			AppendLowerUtf8(Haystack, Default.m_pSearchKeywords);
			AppendLowerUtf8(Haystack, Default.m_pDescription);
			AppendLowerUtf8(Haystack, Default.m_pDescription != nullptr ? Localize(Default.m_pDescription) : nullptr);
			for(size_t SettingIndex = 0; SettingIndex < SettingCount; ++SettingIndex)
			{
				const SCardSettingSearch &Setting = pSettings[SettingIndex];
				AppendLowerUtf8(Haystack, Setting.m_pLabel);
				// 上下文为空时必须走默认上下文，否则 Localize 内部会对空指针构造 string_view。
				const char *pContext = Setting.m_pContext != nullptr ? Setting.m_pContext : "";
				AppendLowerUtf8(Haystack, Setting.m_pLabel != nullptr ? Localize(Setting.m_pLabel, pContext) : nullptr);
				AppendLowerUtf8(Haystack, Setting.m_pConfigName);
				AppendLowerUtf8(Haystack, Setting.m_pAliases);
			}
		}
		// 大小相同不代表内容完整，键与整份检索文本必须一起提交。
		s_vHaystacks.swap(vHaystacks);
		s_Language.swap(Language);
		s_LanguageCount = LanguageCount;
		return s_vHaystacks;
	}

	static std::vector<SCardSearchResult> SearchCardsMatching(const std::vector<std::string> &vTokens, const qm_card_order::CModel &Model, bool AllowFuzzy, bool Sixup)
	{
		std::vector<SCardSearchResult> vResults;
		if(vTokens.empty())
			return vResults;

		struct SCandidate
		{
			SCardSearchResult m_Result;
			int m_Score = 0;
		};
		std::vector<SCandidate> vCandidates;
		const std::vector<SCardDefault> &vDefaults = DefaultsTable();
		const std::vector<std::string> &vHaystacks = SearchHaystacks();
		std::vector<std::string> vLowerTokens;
		vLowerTokens.reserve(vTokens.size());
		for(const std::string &Token : vTokens)
			vLowerTokens.push_back(LowerUtf8(Token.c_str()));
		std::vector<SFuzzySearchToken> vFuzzyTokens;
		if(AllowFuzzy)
		{
			vFuzzyTokens.reserve(vTokens.size());
			for(const std::string &LowerToken : vLowerTokens)
				vFuzzyTokens.emplace_back(LowerToken.c_str());
			if(std::none_of(vFuzzyTokens.begin(), vFuzzyTokens.end(), [](const auto &Token) { return Token.m_Length != 0; }))
				return vResults;
		}
		vCandidates.reserve(vDefaults.size());
		for(size_t CardIndex = 0; CardIndex < vDefaults.size(); ++CardIndex)
		{
			const SCardDefault &Default = vDefaults[CardIndex];
			if(Default.m_pStableId == nullptr)
				continue;
			// 查询词缺失时只允许一个词进入错字容错，避免把不相干的词分开凑分。
			bool HaystackMiss = false;
			size_t FuzzyTokenIndex = vTokens.size();
			for(size_t Index = 0; Index < vLowerTokens.size(); ++Index)
			{
				if(vHaystacks[CardIndex].find(vLowerTokens[Index]) != std::string::npos)
					continue;
				if(!AllowFuzzy || FuzzyTokenIndex != vTokens.size() || vFuzzyTokens[Index].m_Length == 0)
				{
					HaystackMiss = true;
					break;
				}
				FuzzyTokenIndex = Index;
			}
			if(HaystackMiss)
				continue;
			const auto FieldScore = [&](const char *pField, size_t Index, int Weight, bool FuzzyField = true) {
				const auto *pFuzzyToken = FuzzyField && Index == FuzzyTokenIndex ? &vFuzzyTokens[Index] : nullptr;
				return SearchMatchScore(pField, vTokens[Index], Weight, pFuzzyToken);
			};
			// 搜索时才解析设置表：静态注册器可能晚于 DefaultsTable 的首次构建。
			const qm_card_registry::SCardSettingSearch *pSettings = nullptr;
			size_t SettingCount = 0;
			qm_card_catalog::FindSearchMetadata(Default.m_pStableId, &pSettings, &SettingCount);
			const char *pLocalizedTitle = Default.m_pTitle != nullptr ? Localize(Default.m_pTitle) : "";
			const char *pLocalizedDescription = Default.m_pDescription != nullptr ? Localize(Default.m_pDescription) : "";
			SCandidate Candidate;
			int Score = 0;
			bool MatchesAllTokens = true;
			for(size_t TokenIndex = 0; TokenIndex < vTokens.size(); ++TokenIndex)
			{
				int TokenScore = std::max(FieldScore(pLocalizedTitle, TokenIndex, SEARCH_WEIGHT_TITLE), FieldScore(Default.m_pTitle, TokenIndex, SEARCH_WEIGHT_TITLE));
				TokenScore = std::max(TokenScore, FieldScore(Default.m_pSearchKeywords, TokenIndex, SEARCH_WEIGHT_KEYWORDS));
				TokenScore = std::max(TokenScore, FieldScore(pLocalizedDescription, TokenIndex, SEARCH_WEIGHT_DESCRIPTION, false));
				TokenScore = std::max(TokenScore, FieldScore(Default.m_pDescription, TokenIndex, SEARCH_WEIGHT_DESCRIPTION, false));
				for(size_t Index = 0; Index < SettingCount; ++Index)
				{
					const SCardSettingSearch &Setting = pSettings[Index];
					const char *pContext = Setting.m_pContext != nullptr ? Setting.m_pContext : "";
					const char *pLocalizedLabel = Setting.m_pLabel != nullptr ? Localize(Setting.m_pLabel, pContext) : nullptr;
					const int LabelScore = std::max(FieldScore(Setting.m_pLabel, TokenIndex, SEARCH_WEIGHT_LABEL), FieldScore(pLocalizedLabel, TokenIndex, SEARCH_WEIGHT_LABEL));
					const int ConfigScore = FieldScore(Setting.m_pConfigName, TokenIndex, SEARCH_WEIGHT_CONFIG, false);
					TokenScore = std::max(TokenScore, LabelScore);
					TokenScore = std::max(TokenScore, ConfigScore);
					TokenScore = std::max(TokenScore, FieldScore(Setting.m_pAliases, TokenIndex, SEARCH_WEIGHT_ALIAS));
				}
				if(TokenScore == 0)
				{
					MatchesAllTokens = false;
					break;
				}
				Score += TokenScore;
			}
			if(!MatchesAllTokens)
				continue;

			// 命中项按设置项累计分数：同时命中多个查询词的标签优先展示，最多保留前几条。
			struct SSettingMatch
			{
				int m_Score;
				const SCardSettingSearch *m_pSetting;
				const char *m_pDisplay;
			};
			std::vector<SSettingMatch> vSettingMatches;
			for(size_t Index = 0; Index < SettingCount; ++Index)
			{
				const SCardSettingSearch &Setting = pSettings[Index];
				const char *pLocalizedLabel = Setting.m_pLabel != nullptr ? Localize(Setting.m_pLabel, Setting.m_pContext) : nullptr;
				const char *pLabel = pLocalizedLabel != nullptr && pLocalizedLabel[0] != '\0' ? pLocalizedLabel : Setting.m_pLabel;
				int SettingScore = 0;
				const char *pDisplay = nullptr;
				for(size_t TokenIndex = 0; TokenIndex < vTokens.size(); ++TokenIndex)
				{
					const int LabelScore = std::max(FieldScore(Setting.m_pLabel, TokenIndex, SEARCH_WEIGHT_LABEL), FieldScore(pLocalizedLabel, TokenIndex, SEARCH_WEIGHT_LABEL));
					const int ConfigScore = FieldScore(Setting.m_pConfigName, TokenIndex, SEARCH_WEIGHT_CONFIG, false);
					SettingScore += std::max({LabelScore, ConfigScore, FieldScore(Setting.m_pAliases, TokenIndex, SEARCH_WEIGHT_ALIAS)});
					if(LabelScore > 0)
						pDisplay = pLabel;
					else if(ConfigScore > 0 && pDisplay == nullptr)
						pDisplay = Setting.m_pConfigName;
				}
				if(SettingScore == 0)
					continue;
				// 只命中别名时，仍用实际标签或配置名定位。
				if(pDisplay == nullptr)
					pDisplay = pLabel != nullptr && pLabel[0] != '\0' ? pLabel : Setting.m_pConfigName;
				if(pDisplay != nullptr && (Setting.m_pConfigName != nullptr || str_length(pDisplay) <= SEARCH_MAX_MATCH_TEXT))
					vSettingMatches.push_back({SettingScore, &Setting, pDisplay});
			}
			std::stable_sort(vSettingMatches.begin(), vSettingMatches.end(), [](const auto &Left, const auto &Right) { return Left.m_Score > Right.m_Score; });
			// 先按分数排序再填键：展示的前几条命中项一定拥有定位键，不会滚到声明顺序更靠前的其他行。
			for(const auto &Match : vSettingMatches)
			{
				AddSearchMatch(Candidate.m_Result.m_vMatches, Match.m_pDisplay);
				AddSearchKey(Candidate.m_Result.m_vMatchKeys, Match.m_pDisplay);
				AddSearchKey(Candidate.m_Result.m_vMatchKeys, Match.m_pSetting->m_pLabel);
				AddSearchKey(Candidate.m_Result.m_vMatchKeys, Match.m_pSetting->m_pConfigName);
			}

			// 旧入口只贡献检索词；命中后展示实际承载设置的卡片，并按该 ID 去重。
			const auto Target = ResolveCardNavigationTarget(Default, Model, Sixup);
			const SCardDefault *pCard = Default.m_pNavigationStableId != nullptr ? FindByStableId(Target.m_pStableId) : &Default;
			if(pCard == nullptr)
				pCard = &Default;
			Candidate.m_Score = Score;
			Candidate.m_Result.m_pStableId = pCard->m_pStableId;
			Candidate.m_Result.m_Title = pCard->m_pTitle != nullptr ? Localize(pCard->m_pTitle) : "";
			Candidate.m_Result.m_Description = ResolveLocalizedDescription(*pCard);
			Candidate.m_Result.m_Target = Target;
			const auto Existing = std::find_if(vCandidates.begin(), vCandidates.end(), [pCard](const SCandidate &Other) {
				return str_comp(Other.m_Result.m_pStableId, pCard->m_pStableId) == 0;
			});
			if(Existing != vCandidates.end())
			{
				// 同一张承载卡被多个旧入口命中时，保留分数更高、命中项更贴切的那条。
				if(Candidate.m_Score > Existing->m_Score)
					*Existing = std::move(Candidate);
				continue;
			}
			vCandidates.push_back(std::move(Candidate));
		}

		std::stable_sort(vCandidates.begin(), vCandidates.end(), [](const SCandidate &Left, const SCandidate &Right) { return Left.m_Score > Right.m_Score; });
		vResults.reserve(vCandidates.size());
		for(SCandidate &Candidate : vCandidates)
			vResults.push_back(std::move(Candidate.m_Result));
		return vResults;
	}

	static std::vector<SCardSearchResult> SearchCardsPrimary(const char *pQuery, const qm_card_order::CModel &Model, bool Sixup)
	{
		if(pQuery == nullptr || !str_utf8_check(pQuery))
			return {};
		const auto vTokens = SplitSearchQuery(pQuery);
		auto vResults = SearchCardsMatching(vTokens, Model, false, Sixup);
		if(!vResults.empty() || vTokens.empty())
			return vResults;

		// 精确输入优先，其次尝试问句中的检索词。两次均无命中才允许错字容错。
		const std::string Normalized = qm_settings_search::NormalizeQuery(pQuery);
		const std::string Question(qm_settings_search::StripQuestion(Normalized));
		const auto vQuestionTokens = SplitSearchQuery(Question.c_str());
		if(vQuestionTokens != vTokens)
		{
			vResults = SearchCardsMatching(vQuestionTokens, Model, false, Sixup);
			if(!vResults.empty())
				return vResults;
		}
		const auto vParticleTokens = BuildParticleStrippedTokens(vQuestionTokens);
		if(vParticleTokens != vQuestionTokens)
		{
			vResults = SearchCardsMatching(vParticleTokens, Model, false, Sixup);
			if(!vResults.empty())
				return vResults;
		}
		vResults = SearchCardsMatching(vQuestionTokens, Model, true, Sixup);
		if(!vResults.empty() || vParticleTokens == vQuestionTokens)
			return vResults;
		return SearchCardsMatching(vParticleTokens, Model, true, Sixup);
	}

	std::vector<SCardSearchResult> SearchCards(const char *pQuery, const qm_card_order::CModel &Model, bool Sixup)
	{
		auto vResults = SearchCardsPrimary(pQuery, Model, Sixup);
		if(pQuery == nullptr || !str_utf8_check(pQuery))
			return vResults;
		// 主检索管线只覆盖整词/错字；未命中时交给本地化索引做拼音与跨字缩写匹配。
		if(vResults.empty())
			return SearchCardsLocalized(pQuery, Model, Sixup);
		// 主检索可能只命中卡片标题或错字行；用本地化索引补齐行定位键，保持原有排序。
		for(auto &Localized : SearchCardsLocalized(pQuery, Model, Sixup))
		{
			const auto Existing = std::find_if(vResults.begin(), vResults.end(), [&Localized](const SCardSearchResult &Result) {
				return str_comp(Result.m_pStableId, Localized.m_pStableId) == 0;
			});
			if(Existing == vResults.end())
				continue;
			if(Existing->m_vMatches.empty())
				Existing->m_vMatches = std::move(Localized.m_vMatches);
			for(std::string &Key : Localized.m_vMatchKeys)
			{
				if(std::find(Existing->m_vMatchKeys.begin(), Existing->m_vMatchKeys.end(), Key) == Existing->m_vMatchKeys.end())
					Existing->m_vMatchKeys.push_back(std::move(Key));
			}
		}
		return vResults;
	}

	void PrepareSearchIndex()
	{
		SearchHaystacks();
		PrepareLocalizedSearchIndex();
	}

	const char *MigrateLegacyKey(const char *pLegacyKey)
	{
		if(pLegacyKey == nullptr)
			return nullptr;
		// 从注册表派生：构造 stableId="qm:"+legacyKey 查表（DRY，不硬编码 key 列表）。
		// UI 名（如 keyword_reply）不在注册表，构造后查不到→nullptr，天然以持久化 key 为权威。
		char aStableId[128];
		str_format(aStableId, sizeof(aStableId), "qm:%s", pLegacyKey);
		const SCardDefault *D = FindByStableId(aStableId);
		return D != nullptr ? D->m_pStableId : nullptr;
	}

	namespace
	{
		// 瀑布分配的高度权重：卡片头（标题行 + 内边距）换算成的行数。
		constexpr int DEFAULT_CARD_HEADER_ROWS = 2;
		// 检索表每行控件通常登记「标签 + 配置名」两条，两条条目约等于一行可见内容。
		constexpr int DEFAULT_CARD_SEARCH_ENTRIES_PER_ROW = 2;
		// 没登记检索表的卡片（链接卡、部分预览卡）按等权兜底：两三行内容的短卡。
		// 等权是「高度未知」时的对称兜底，不猜测具体像素。
		constexpr int DEFAULT_CARD_UNKNOWN_ROWS = 6;

		// 单个 tab 的瀑布状态：两列累计高度 + 两列列内序号 + 全宽卡序号。
		struct STabColumnState
		{
			const char *m_pTab = nullptr;
			int m_aHeight[2] = {0, 0};
			// 列内序号沿注册表顺序单调递增：全宽卡重置的是高度，不是序号，
			// 否则全宽卡之后的卡会用一个更小的序号插到它前面（NormalizeColumns 按 (列, 序号) 稳定排序）。
			int m_aNextOrder[2] = {0, 0};
			int m_FullWidthNextOrder = 0;
		};

		STabColumnState &FindOrAddTabState(std::vector<STabColumnState> &vStates, const char *pTab)
		{
			for(STabColumnState &State : vStates)
			{
				if(str_comp(State.m_pTab, pTab) == 0)
					return State;
			}
			vStates.push_back({});
			vStates.back().m_pTab = pTab;
			return vStates.back();
		}

		// 静态高度权重：检索表登记的条目数与卡片实际行数同向，用它估计内容高度；
		// 没有登记检索表（链接卡、预览卡）时退回等权兜底，保证默认布局可预测、可复现。
		int EstimateDefaultCardWeight(const SCardDefault &Default)
		{
			// 没有自己的 deck 渲染器：功能由别的卡承载，不占任何列高。
			if(Default.m_pNavigationStableId != nullptr)
				return 0;
			const SCardSettingSearch *pSettings = nullptr;
			size_t SettingCount = 0;
			if(!qm_card_catalog::FindSearchMetadata(Default.m_pStableId, &pSettings, &SettingCount) || SettingCount == 0)
				return DEFAULT_CARD_UNKNOWN_ROWS;
			const int Rows = (static_cast<int>(SettingCount) + DEFAULT_CARD_SEARCH_ENTRIES_PER_ROW - 1) / DEFAULT_CARD_SEARCH_ENTRIES_PER_ROW;
			return DEFAULT_CARD_HEADER_ROWS + Rows;
		}

		// 对称瀑布：按注册表顺序把每张半宽卡放进累计高度更矮的一列（等高放左列），
		// 全宽卡独占一行并把两列高度清零；列内序号只增不减，读序等于注册表顺序。
		std::vector<qm_card_order::SEntry> BuildWaterfallEntries(const std::vector<SCardDefault> &vDefaults)
		{
			std::vector<qm_card_order::SEntry> vEntries;
			std::vector<STabColumnState> vStates;
			vEntries.reserve(vDefaults.size());
			vStates.reserve(32);
			for(const SCardDefault &Default : vDefaults)
			{
				if(Default.m_pStableId == nullptr)
					continue;
				if(Default.m_pDefaultTab == nullptr)
				{
					// 没有 tab 归属的条目不属于任何页面，不参与瀑布，固定全宽首位。
					vEntries.push_back({Default.m_pStableId, nullptr, 0, 0});
					continue;
				}
				STabColumnState &State = FindOrAddTabState(vStates, Default.m_pDefaultTab);
				if(Default.m_FullWidth)
				{
					vEntries.push_back({Default.m_pStableId, Default.m_pDefaultTab, 0, State.m_FullWidthNextOrder++});
					State.m_aHeight[0] = 0;
					State.m_aHeight[1] = 0;
					continue;
				}
				const int Side = State.m_aHeight[0] <= State.m_aHeight[1] ? 0 : 1;
				vEntries.push_back({Default.m_pStableId, Default.m_pDefaultTab, Side + 1, State.m_aNextOrder[Side]++});
				State.m_aHeight[Side] += EstimateDefaultCardWeight(Default);
			}
			return vEntries;
		}

		const std::vector<qm_card_order::SEntry> &ComputedDefaultEntries()
		{
			// 与 DefaultsTable() 一样只在首次使用时构建：注册表是不可变数据，
			// 检索表在静态初始化完成后才被读取（卡片模块的静态注册器先于首次调用）。
			static const std::vector<qm_card_order::SEntry> s_vEntries = BuildWaterfallEntries(DefaultsTable());
			return s_vEntries;
		}
	}

	int DefaultCardHeightWeight(const char *pStableId)
	{
		const SCardDefault *pDefault = FindByStableId(pStableId);
		return pDefault != nullptr ? EstimateDefaultCardWeight(*pDefault) : 0;
	}

	const qm_card_order::SEntry *FindDefaultPlacement(const char *pStableId)
	{
		if(pStableId == nullptr)
			return nullptr;
		const auto &vEntries = ComputedDefaultEntries();
		const auto Id = [&](size_t Index) -> std::string_view { return vEntries[Index].m_pStableId; };
		static const CQmStableIdIndex<512> s_Index(vEntries.size(), Id);
		return s_Index.Find(pStableId, vEntries, Id);
	}

	std::vector<qm_card_order::SEntry> BuildDefaultEntries()
	{
		return ComputedDefaultEntries();
	}

	bool RepairRemovedModernTabs(qm_card_order::CModel &Model)
	{
		struct SMove
		{
			const char *m_pStableId;
			const char *m_pSourceTab;
			const char *m_pTargetTab;
			int m_Column;
			int m_Order;
		};
		std::vector<SMove> vMoves;
		for(int Index = 0; Index < Model.Count(); ++Index)
		{
			const auto &Entry = Model.Entry(Index);
			if(Entry.m_pDefaultTab == nullptr || str_startswith(Entry.m_pDefaultTab, "modern-") == nullptr)
				continue;
			const auto *pDefault = FindByStableId(Entry.m_pStableId);
			if(pDefault == nullptr || pDefault->m_pDefaultTab == nullptr || str_startswith(pDefault->m_pDefaultTab, "modern-") != nullptr)
				continue;
			vMoves.push_back({Entry.m_pStableId, Entry.m_pDefaultTab, pDefault->m_pDefaultTab, Entry.m_Column, Entry.m_OrderInColumn});
		}
		// 先保存源顺序；逐张搬动会重排源列，不能再用变化后的序号恢复布局。
		std::stable_sort(vMoves.begin(), vMoves.end(), [](const SMove &Left, const SMove &Right) {
			const int SourceCompare = str_comp(Left.m_pSourceTab, Right.m_pSourceTab);
			return SourceCompare != 0 ? SourceCompare < 0 : Left.m_Order < Right.m_Order;
		});
		for(const auto &Move : vMoves)
		{
			// 有效旧页的卡片保持原顺序，恢复的卡片按各自源分类顺序追加。
			const int Order = static_cast<int>(Model.ColumnIndices(Move.m_pTargetTab, Move.m_Column).size());
			Model.MoveToTab(Move.m_pStableId, Move.m_pTargetTab, Move.m_Column, Order);
		}
		return !vMoves.empty();
	}

	bool RepairLegacyBindTab(qm_card_order::CModel &Model)
	{
		bool Changed = false;
		for(const char *pStableId : {"qm:bind_editor", "qm:bind_overview"})
		{
			const int Index = Model.FindByStableId(pStableId);
			if(Index < 0 || Model.Entry(Index).m_pDefaultTab == nullptr || str_comp(Model.Entry(Index).m_pDefaultTab, "bind") != 0)
				continue;
			const qm_card_order::SEntry *pPlacement = FindDefaultPlacement(pStableId);
			if(pPlacement == nullptr)
				continue;
			Model.MoveToTab(pStableId, pPlacement->m_pDefaultTab, pPlacement->m_Column, pPlacement->m_OrderInColumn);
			Changed = true;
		}
		return Changed;
	}

	bool RepairLegacyKeyBindsTab(qm_card_order::CModel &Model)
	{
		const char *pStableId = "qm:key_binds";
		const int Index = Model.FindByStableId(pStableId);
		if(Index < 0 || Model.Entry(Index).m_pDefaultTab == nullptr || str_comp(Model.Entry(Index).m_pDefaultTab, "function") != 0)
			return false;
		const qm_card_order::SEntry *pPlacement = FindDefaultPlacement(pStableId);
		if(pPlacement == nullptr)
			return false;
		// 控制页原有卡片顺序保持不变；迁入卡追加到其默认列的末尾。
		Model.MoveToTab(pStableId, pPlacement->m_pDefaultTab, pPlacement->m_Column, static_cast<int>(Model.ColumnIndices(pPlacement->m_pDefaultTab, pPlacement->m_Column).size()));
		return true;
	}

	bool RepairLegacyCreditsTabs(qm_card_order::CModel &Model)
	{
		bool Changed = false;
		for(const qm_card_order::SEntry &Default : BuildDefaultEntries())
		{
			if(str_startswith(Default.m_pDefaultTab, "credits-") == nullptr && str_comp(Default.m_pStableId, "deck:tclient-info-files") != 0)
				continue;
			const int Index = Model.FindByStableId(Default.m_pStableId);
			if(Index < 0)
				continue;
			const char *pTab = Model.Entry(Index).m_pDefaultTab;
			if(pTab == nullptr || (str_comp(pTab, "qmclient-contributors") != 0 && str_comp(pTab, "qmclient-contributors-ddnet") != 0 && str_comp(pTab, "tclient-info") != 0 && str_comp(pTab, "credits-other") != 0))
				continue;
			Model.MoveToTab(Default.m_pStableId, Default.m_pDefaultTab, Default.m_Column, Default.m_OrderInColumn);
			Changed = true;
		}
		return Changed;
	}

	bool RepairLegacyGraphicsVisualCards(qm_card_order::CModel &Model)
	{
		// 两张卡的新归属固定来自注册表：tab 是「页」这一个维度，注册表说了算，
		// 持久化顺序只保留列与列内次序。搬过去时追加到该页首列末尾，
		// 阅读序保持「卡片效果 → 界面主题 → 图标 → 界面动效」。
		const char *apMovedCards[] = {"deck:graphics-icons", "deck:graphics-interaction"};
		bool Changed = false;
		for(const char *pStableId : apMovedCards)
		{
			const int Index = Model.FindByStableId(pStableId);
			if(Index < 0)
				continue;
			const auto &Entry = Model.Entry(Index);
			if(Entry.m_pDefaultTab != nullptr && str_comp(Entry.m_pDefaultTab, "graphics-visual") == 0)
				continue;
			// 列与列内次序取注册表默认落位：半宽卡由瀑布分配到左/右列，
			// 固定塞进 0 列（全宽列）会让胶囊行错位。
			const qm_card_order::SEntry *pPlacement = FindDefaultPlacement(pStableId);
			const int Column = pPlacement != nullptr ? pPlacement->m_Column : 1;
			int Order = pPlacement != nullptr ? pPlacement->m_OrderInColumn : 0;
			Order = std::min(Order, (int)Model.ColumnIndices("graphics-visual", Column).size());
			Model.MoveToTab(pStableId, "graphics-visual", Column, Order);
			Changed = true;
		}
		return Changed;
	}

	bool RepairLegacyChatBubbleTab(qm_card_order::CModel &Model)
	{
		const char *pStableId = "qm:chat_bubble";
		const int Index = Model.FindByStableId(pStableId);
		if(Index < 0 || Model.Entry(Index).m_pDefaultTab == nullptr || str_comp(Model.Entry(Index).m_pDefaultTab, "visual") != 0)
			return false;
		const qm_card_order::SEntry *pPlacement = FindDefaultPlacement(pStableId);
		if(pPlacement == nullptr)
			return false;
		// 追加到默认列末尾，保留聊天页现有卡片顺序；已经移入聊天页的自定位置不再改动。
		Model.MoveToTab(pStableId, pPlacement->m_pDefaultTab, pPlacement->m_Column, static_cast<int>(Model.ColumnIndices(pPlacement->m_pDefaultTab, pPlacement->m_Column).size()));
		return true;
	}

	bool RepairLegacyBindStatusHudTab(qm_card_order::CModel &Model)
	{
		const char *pStableId = "qm:bind_status_hud";
		const int Index = Model.FindByStableId(pStableId);
		if(Index < 0 || Model.Entry(Index).m_pDefaultTab == nullptr || str_comp(Model.Entry(Index).m_pDefaultTab, "hud") != 0)
			return false;
		const qm_card_order::SEntry *pPlacement = FindDefaultPlacement(pStableId);
		if(pPlacement == nullptr)
			return false;
		// 追加到默认列末尾，保留 HUD 页已有排序；已经放在目标页的自定义位置不再改动。
		Model.MoveToTab(pStableId, pPlacement->m_pDefaultTab, pPlacement->m_Column, static_cast<int>(Model.ColumnIndices(pPlacement->m_pDefaultTab, pPlacement->m_Column).size()));
		return true;
	}

	bool RepairLegacyPredictionCardTabs(qm_card_order::CModel &Model)
	{
		// 三张预测卡从 TClient 页（tab=tclient）迁到 DDNet 页的「网络补偿」子页签
		// （tab=ddnet-prediction）。旧存档里它们仍记在 tclient 下，而 TClient 页的
		// 目录清单由注册表派生、已不再包含它们，不修就会「两页都不显示」。
		// 目标位置取默认 placement 的列，追加到该列末尾：网络补偿子页签里已有用户的
		// 自定顺序（例如把新卡拖到别处）不被改写，重复加载也不会改变结果。
		bool Changed = false;
		for(const char *pStableId : {"tclient:input", "tclient:anti-latency-tools", "tclient:improved-anti-ping"})
		{
			const int Index = Model.FindByStableId(pStableId);
			if(Index < 0 || Model.Entry(Index).m_pDefaultTab == nullptr || str_comp(Model.Entry(Index).m_pDefaultTab, "tclient") != 0)
				continue;
			const qm_card_order::SEntry *pPlacement = FindDefaultPlacement(pStableId);
			if(pPlacement == nullptr)
				continue;
			Model.MoveToTab(pStableId, pPlacement->m_pDefaultTab, pPlacement->m_Column, static_cast<int>(Model.ColumnIndices(pPlacement->m_pDefaultTab, pPlacement->m_Column).size()));
			Changed = true;
		}
		return Changed;
	}

	bool RepairLegacyEntityOverlayTab(qm_card_order::CModel &Model)
	{
		const char *pStableId = "qm:entity_overlay";
		const int Index = Model.FindByStableId(pStableId);
		if(Index < 0 || Model.Entry(Index).m_pDefaultTab == nullptr)
			return false;
		const qm_card_order::SEntry *pPlacement = FindDefaultPlacement(pStableId);
		if(pPlacement == nullptr || str_comp(Model.Entry(Index).m_pDefaultTab, pPlacement->m_pDefaultTab) == 0)
			return false;
		// 实体层卡历史上先后住在视觉页和 DDNet 页，两处旧存档都要迁到当前默认页。
		// 追加到目标列末尾，保留目标页已有卡片顺序；重复加载不再改动。
		Model.MoveToTab(pStableId, pPlacement->m_pDefaultTab, pPlacement->m_Column, static_cast<int>(Model.ColumnIndices(pPlacement->m_pDefaultTab, pPlacement->m_Column).size()));
		return true;
	}

	bool RepairMisplacedCardTabs(qm_card_order::CModel &Model)
	{
		bool Changed = false;
		for(const qm_card_order::SEntry &Default : ComputedDefaultEntries())
		{
			if(Default.m_pStableId == nullptr || Default.m_pDefaultTab == nullptr)
				continue;
			const int Index = Model.FindByStableId(Default.m_pStableId);
			if(Index < 0)
				continue;
			const auto &Current = Model.Entry(Index);
			const bool SameTab = Current.m_pDefaultTab != nullptr && str_comp(Current.m_pDefaultTab, Default.m_pDefaultTab) == 0;
			const bool LeadingPreset = str_comp(Default.m_pStableId, "qm:appearance_preset") == 0;
			if(SameTab && (!LeadingPreset || (Current.m_Column == 0 && Current.m_OrderInColumn == 0)))
				continue;
			// 预设固定在视觉效果页首行，其余迁入卡追加到默认列，保留目标页已有顺序。
			const int Order = LeadingPreset ? 0 : static_cast<int>(Model.ColumnIndices(Default.m_pDefaultTab, Default.m_Column).size());
			Model.MoveToTab(Default.m_pStableId, Default.m_pDefaultTab, Default.m_Column, Order);
			Changed = true;
		}
		return Changed;
	}

	bool RepairLegacyTeeLayout(qm_card_order::CModel &Model)
	{
		const std::vector<qm_card_order::SEntry> vLegacy = {
			{"deck:tee-identity", "tee", 1, 0},
			{"deck:tee-skin-options", "tee", 2, 0},
			{"deck:tee-skin-list", "tee", 0, 0},
			{"deck:tee-skin-queue", "tee", 1, 1},
			{"deck:tee-glow", "tee", 2, 1},
		};
		bool LegacyDefault = true;
		for(const auto &Expected : vLegacy)
		{
			const int Index = Model.FindByStableId(Expected.m_pStableId);
			if(Index < 0)
			{
				LegacyDefault = false;
				break;
			}
			const auto &Entry = Model.Entry(Index);
			LegacyDefault = LegacyDefault && Entry.m_pDefaultTab != nullptr && str_comp(Entry.m_pDefaultTab, "tee") == 0 && Entry.m_Column == Expected.m_Column && Entry.m_OrderInColumn == Expected.m_OrderInColumn;
		}
		bool Changed = false;
		if(LegacyDefault)
		{
			// 目标 = 当前默认布局（瀑布分配结果）：迁移只负责把旧默认布局搬到新默认布局，
			// 不再维护第二份手写列/序。
			std::vector<qm_card_order::SEntry> vTarget;
			vTarget.reserve(vLegacy.size());
			for(const qm_card_order::SEntry &Legacy : vLegacy)
			{
				const qm_card_order::SEntry *pPlacement = FindDefaultPlacement(Legacy.m_pStableId);
				if(pPlacement != nullptr)
					vTarget.push_back(*pPlacement);
			}
			const std::vector<const char *> vAllowed = {"deck:tee-identity", "deck:tee-skin-options", "deck:tee-skin-list", "deck:tee-skin-queue", "deck:tee-glow", "qm:skin_appearance", "qm:skin_transition", "tclient:rainbow", "tclient:tee-trails"};
			if(vTarget.size() == vLegacy.size())
				Changed = qm_card_order::MigrateExactLayout(Model, "tee", vLegacy, vTarget, vAllowed);
		}
		const int Appearance = Model.FindByStableId("qm:skin_appearance");
		const qm_card_order::SEntry *pAppearancePlacement = FindDefaultPlacement("qm:skin_appearance");
		if(Appearance >= 0 && pAppearancePlacement != nullptr && Model.Entry(Appearance).m_pDefaultTab != nullptr &&
			str_comp(Model.Entry(Appearance).m_pDefaultTab, "visual") == 0)
		{
			const int AppearanceColumn = pAppearancePlacement->m_Column;
			Model.MoveToTab("qm:skin_appearance", pAppearancePlacement->m_pDefaultTab, AppearanceColumn,
				LegacyDefault && Changed ? pAppearancePlacement->m_OrderInColumn :
							   static_cast<int>(Model.ColumnIndices(pAppearancePlacement->m_pDefaultTab, AppearanceColumn).size()));
			Changed = true;
		}
		return Changed;
	}
} // namespace qm_card_registry
