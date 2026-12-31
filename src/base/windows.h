/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#ifndef BASE_WINDOWS_H
#define BASE_WINDOWS_H

#include "detect.h"

#if defined(CONF_FAMILY_WINDOWS)

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

/**
 * Windows-specific functionality.
 *
 * @defgroup Windows Windows
 */

/**
 * Formats a Windows error code as a human-readable string.
 *
 * @ingroup Windows
 *
 * @param error The Windows error code.
 *
 * @return A new std::string representing the error code, or an empty string if allocation fails.
 */
std::string windows_format_system_message(unsigned long error) noexcept;

/**
 * Converts an array of arguments into a wide string with proper escaping for Windows command-line usage.
 *
 * @ingroup Windows
 *
 * @param arguments Array of arguments.
 * @param num_arguments The number of arguments.
 *
 * @return Wide string of arguments with escaped quotes.
 */
std::wstring windows_args_to_wide(const char **arguments, size_t num_arguments);

/**
 * Converts a UTF-8 encoded string to a wide character string
 * for use with the Windows API.
 *
 * @ingroup Windows
 *
 * @param str The UTF-8 encoded string to convert.
 *
 * @return The argument as a wide character string.
 *
 * @remark The strings are treated as null-terminated strings.
 * @remark Fails with assertion error if passed UTF-8 is invalid.
 */
std::wstring windows_utf8_to_wide(const char *str);

/**
 * Converts a wide character string obtained from the Windows API
 * to a UTF-8 encoded string.
 *
 * @ingroup Windows
 *
 * @param wide_str The wide character string to convert.
 *
 * @return The argument as a UTF-8 encoded string, wrapped in an optional.
 * Returns an empty optional if the input is null, invalid, or could not be converted.
 *
 * @remark The strings are treated as null-terminated strings.
 */
std::optional<std::string> windows_wide_to_utf8(const wchar_t *wide_str) noexcept;

// 空值和未设置均返回空字符串。系统读取失败或 UTF-16 无效时返回 std::nullopt。
std::optional<std::string> windows_getenv_utf8(const wchar_t *name) noexcept;

// 必须带盘符和根分隔符，或指定 UNC 共享。单独的根分隔符仍依赖当前盘符。
bool windows_is_absolute_path(std::string_view path) noexcept;

// 转换有界 UTF-16 字符串，读取止于 wide_end；缺少终止符或转换失败时返回空值。
std::optional<std::string> windows_wide_to_utf8_bounded(const wchar_t *wide_str, const wchar_t *wide_end) noexcept;
// 写入现有字符串，内存分配异常由调用方处理。
bool windows_wide_to_utf8_bounded(const wchar_t *wide_str, const wchar_t *wide_end, std::string &result);

// 注册表容量按wchar_t元素计，返回长度按字节计；终止符必须位于返回范围内。
std::optional<std::string> windows_registry_string_to_utf8(const wchar_t *wide_str, size_t capacity, size_t bytes) noexcept;

/**
 * This is a RAII wrapper to initialize/uninitialize the Windows COM library,
 * which may be necessary for using the @link os_open_file @endlink and
 * @link os_open_link @endlink functions.
 * Must be used on every thread. It's automatically used on threads created
 * with @link thread_init @endlink. Pass `true` to the constructor on threads
 * that own a window (i.e. pump a message queue).
 *
 * @ingroup Windows
 */
class CWindowsComLifecycle
{
	bool m_Initialized;

public:
	enum class EInitMode
	{
		REQUIRED,
		CHECKED,
	};
	// CHECKED 由调用方处理失败；S_FALSE 同样持有一次需要释放的初始化引用。
	CWindowsComLifecycle(bool HasWindow, EInitMode InitMode = EInitMode::REQUIRED);
	~CWindowsComLifecycle();
	CWindowsComLifecycle(const CWindowsComLifecycle &) = delete;
	CWindowsComLifecycle &operator=(const CWindowsComLifecycle &) = delete;
	[[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
};

/**
 * Registers a protocol handler.
 *
 * @ingroup Windows
 *
 * @param protocol_name The name of the protocol.
 * @param executable The absolute path of the executable that will be associated with the protocol.
 * @param updated Pointer to a variable that will be set to `true`, iff the shell needs to be updated.
 *
 * @return `true` on success, `false` on failure.
 *
 * @remark The caller must later call @link windows_shell_update @endlink, iff the shell needs to be updated.
 */
bool windows_shell_register_protocol(const char *protocol_name, const char *executable, bool *updated);

/**
 * Registers a file extension.
 *
 * @ingroup Windows
 *
 * @param extension The file extension, including the leading dot.
 * @param description A readable description for the file extension.
 * @param executable_name A unique name that will used to describe the application.
 * @param executable The absolute path of the executable that will be associated with the file extension.
 * @param updated Pointer to a variable that will be set to `true`, iff the shell needs to be updated.
 *
 * @return `true` on success, `false` on failure.
 *
 * @remark The caller must later call @link windows_shell_update @endlink, iff the shell needs to be updated.
 */
bool windows_shell_register_extension(const char *extension, const char *description, const char *executable_name, const char *executable, bool *updated);

/**
 * Registers an application.
 *
 * @ingroup Windows
 *
 * @param name Readable name of the application.
 * @param executable The absolute path of the executable being registered.
 * @param updated Pointer to a variable that will be set to `true`, iff the shell needs to be updated.
 *
 * @return `true` on success, `false` on failure.
 *
 * @remark The caller must later call @link windows_shell_update @endlink, iff the shell needs to be updated.
 */
bool windows_shell_register_application(const char *name, const char *executable, bool *updated);

/**
 * Unregisters a protocol or file extension handler.
 *
 * @ingroup Windows
 *
 * @param shell_class The shell class to delete.
 * For protocols this is the name of the protocol.
 * For file extensions this is the program ID associated with the file extension.
 * @param updated Pointer to a variable that will be set to `true`, iff the shell needs to be updated.
 *
 * @return `true` on success, `false` on failure.
 *
 * @remark The caller must later call @link windows_shell_update @endlink, iff the shell needs to be updated.
 */
bool windows_shell_unregister_class(const char *shell_class, bool *updated);

/**
 * Unregisters an application.
 *
 * @ingroup Windows
 *
 * @param executable The absolute path of the executable being unregistered.
 * @param updated Pointer to a variable that will be set to `true`, iff the shell needs to be updated.
 *
 * @return `true` on success, `false` on failure.
 *
 * @remark The caller must later call @link windows_shell_update @endlink, iff the shell needs to be updated.
 */
bool windows_shell_unregister_application(const char *executable, bool *updated);

/**
 * Notifies the system that a protocol or file extension has been changed and the shell needs to be updated.
 *
 * @ingroup Windows
 *
 * @remark This is a potentially expensive operation, so it should only be called when necessary.
 */
void windows_shell_update();

#endif

#endif
