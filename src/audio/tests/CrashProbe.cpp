// Scan-only regression fixture. Never load this module into the main host.
#include <windows.h>

extern "C" __declspec(dllexport) bool InitDll() { return true; }
extern "C" __declspec(dllexport) bool ExitDll() { return true; }
extern "C" __declspec(dllexport) void* GetPluginFactory()
{
    ExitProcess(88); // Simulate a broken vendor module terminating its host.
    return nullptr;
}
