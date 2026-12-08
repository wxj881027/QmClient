#include <napi/native_api.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <string>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>

namespace
{

	napi_value PrepareEngine(napi_env Env, napi_callback_info Info)
	{
		size_t Argc = 1;
		napi_value aArgv[1];
		if(napi_get_cb_info(Env, Info, &Argc, aArgv, nullptr, nullptr) != napi_ok || Argc != 1)
		{
			napi_throw_type_error(Env, nullptr, "Expected one engine directory argument");
			return nullptr;
		}

		size_t Length = 0;
		if(napi_get_value_string_utf8(Env, aArgv[0], nullptr, 0, &Length) != napi_ok || Length == 0)
		{
			napi_throw_type_error(Env, nullptr, "Engine directory must be a non-empty string");
			return nullptr;
		}

		std::vector<char> Buffer(Length + 1, '\0');
		if(napi_get_value_string_utf8(Env, aArgv[0], Buffer.data(), Buffer.size(), &Length) != napi_ok)
		{
			napi_throw_error(Env, nullptr, "Could not read the engine directory");
			return nullptr;
		}

		const std::string Directory(Buffer.data(), Length);
		if(chdir(Directory.c_str()) != 0)
		{
			napi_throw_error(Env, nullptr, "Could not enter the QmClient engine directory");
			return nullptr;
		}
		setenv("QM_HARMONY_ENGINE_DIR", Directory.c_str(), 1);
		setenv("HOME", Directory.c_str(), 1);
		setenv("XDG_DATA_HOME", (Directory + "/.local/share").c_str(), 1);
		const std::string TempDirectory = Directory + "/tmp";
		mkdir(TempDirectory.c_str(), 0700);
		setenv("TMPDIR", TempDirectory.c_str(), 1);

		napi_value Undefined;
		napi_get_undefined(Env, &Undefined);
		return Undefined;
	}

napi_value SendEscapeKey(napi_env Env, napi_callback_info Info)
{
	(void)Info;
	SDL_Event Event;
	SDL_zero(Event);
	Event.type = SDL_EVENT_KEY_DOWN;
	Event.key.timestamp = SDL_GetTicksNS();
	Event.key.scancode = SDL_SCANCODE_ESCAPE;
	Event.key.key = SDLK_ESCAPE;
	Event.key.mod = SDL_KMOD_NONE;
	Event.key.down = true;
	SDL_PushEvent(&Event);
	Event.type = SDL_EVENT_KEY_UP;
	Event.key.down = false;
	SDL_PushEvent(&Event);

	napi_value Undefined;
	napi_get_undefined(Env, &Undefined);
	return Undefined;
}

	napi_value RegisterQmClient(napi_env Env, napi_value Exports)
	{
		const napi_property_descriptor aDescriptors[] = {
			{"prepareEngine", nullptr, PrepareEngine, nullptr, nullptr, nullptr, napi_default, nullptr},
		{"sendEscapeKey", nullptr, SendEscapeKey, nullptr, nullptr, nullptr, napi_default, nullptr},
		};
		napi_define_properties(Env, Exports, sizeof(aDescriptors) / sizeof(aDescriptors[0]), aDescriptors);
		return Exports;
	}

}

extern "C" __attribute__((constructor)) void RegisterQmClientHarmonyModule()
{
	static napi_module Module = {1, 0, nullptr, RegisterQmClient, "main", nullptr, {0}};
	napi_module_register(&Module);
}
