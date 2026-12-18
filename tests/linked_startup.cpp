// Offline integration test. Pass game directory and an isolated plugin directory
// containing the four built DLLs and linked INIs. Never runs game code or writes
// to the mapped executable. Patches and detours are simulated as successful.
#include "../include/plugin_api.h"
#include "../src/image_anchors.hpp"
#include <string>
#include <vector>

namespace {
using namespace soulash::image_anchors;
const unsigned char* image;
const char* ids[]{"EffectValues","ExtraEffects","Triggers","Variants"};
struct Listener { SoulashExtenderMessageListenerFn callback; void* context; };
std::vector<Listener> listeners;
bool active[4]{};
void Send(const char* sender, unsigned type)
{
    SoulashExtenderMessage message{sender,type,0,nullptr};
    for (auto listener : listeners) listener.callback(&message, listener.context);
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) return 2;
    const std::wstring game = std::wstring(argv[1]) + L"\\";
    const std::wstring folder = std::wstring(argv[2]) + L"\\";
    image = reinterpret_cast<const unsigned char*>(LoadLibraryExW((game + L"Soulash 2.exe").c_str(),
        nullptr, DONT_RESOLVE_DLL_REFERENCES));
    if (!image) return 3;
    SoulashExtenderInterface apis[4]{};
    for (unsigned i = 0; i < 4; ++i)
    {
        auto& api = apis[i];
        api.structureSize = sizeof(api);
        api.interfaceVersion = SOULASH_EXTENDER_INTERFACE_VERSION;
        api.gameBase = const_cast<unsigned char*>(image);
        api.pluginHandle = i + 1;
        api.pluginId = ids[i];
        api.gameDirectory = game.c_str();
        api.pluginDirectory = folder.c_str();
        api.gameExecutableSha256 = "";
        api.log = [](const char* line) { puts(line); };
        api.registerListener = [](unsigned, const char* from, SoulashExtenderMessageListenerFn fn, void* ctx) -> BOOL {
            if (from) return FALSE;
            listeners.push_back({fn,ctx});
            return TRUE;
        };
        api.dispatchMessage = [](unsigned h, unsigned type, const void*, unsigned, const char*) -> BOOL {
            Send(ids[h-1],type);
            return TRUE;
        };
        api.patchMemory = [](unsigned, void*, const void*, size_t) -> BOOL { return TRUE; };
        api.installDetourAuto = [](unsigned, void* target, void*, void** out) -> BOOL {
            *out = target;
            return target != nullptr;
        };
        api.findFunctionsReferencingString = [](unsigned, const char* key, void** results, unsigned capacity, unsigned* count) -> BOOL {
            std::uintptr_t hits[MaximumFunctionHits]{};
            if (!FunctionsReferencingString(image,key,strlen(key),hits,*count)) return FALSE;
            for (unsigned j=0;j<capacity && j<*count;++j) results[j]=reinterpret_cast<void*>(hits[j]);
            return TRUE;
        };
        api.findRttiVtable = [](unsigned, const char* name, void** out) -> BOOL { return RttiVtable(image,name,*out); };
        api.reportStatus = [](unsigned h, unsigned status, const char* detail) -> BOOL {
            printf("%s status %u: %s\n",ids[h-1],status,detail);
            active[h-1] = status == SOULASH_PLUGIN_STATUS_ACTIVE && strstr(detail,"linked gameplay active.") == detail;
            return TRUE;
        };
        const std::string id = ids[i];
        auto module = LoadLibraryW((folder + std::wstring(id.begin(),id.end()) + L".dll").c_str());
        if (!module) return 4;
        auto load = reinterpret_cast<SoulashExtenderPluginLoadFn>(GetProcAddress(module,"SoulashExtenderPluginLoad"));
        if (!load || !load(&api)) return 5;
    }
    Send(SOULASH_EXTENDER_CORE_SENDER,SOULASH_EXTENDER_MSG_POSTLOAD);
    Send(SOULASH_EXTENDER_CORE_SENDER,SOULASH_EXTENDER_MSG_POSTPOSTLOAD);
    unsigned count = 0;
    for (bool enabled : active) if (enabled) ++count;
    printf("Linked plugins active: %u/4\n",count);
    return count == 4 ? 0 : count == 0 ? 1 : 6;
}
