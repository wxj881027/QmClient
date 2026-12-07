#ifndef ENGINE_CLIENT_OPTIONAL_BACKDROP_H
#define ENGINE_CLIENT_OPTIONAL_BACKDROP_H

// 在世界与 HUD 交界处记录背板命令，直到提交才确定本帧是否实际取样。
class IOptionalBackdrop
{
public:
	virtual ~IOptionalBackdrop() = default;
	virtual void BeginBackdropCommands() = 0;
	virtual void EndBackdropCommands() = 0;
	virtual void UseBackdropCommands() = 0;
};

#endif
