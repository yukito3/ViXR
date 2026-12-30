#include "App.h"
#include <commctrl.h>
#include <shellapi.h>

namespace {

LaunchArgs ParseArgs() {
    LaunchArgs out;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return out;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--dump-ui" && i + 1 < argc) {
            out.dumpUiDir = argv[++i];
        } else if (a == L"--verify-exit") {
            out.verifyExit = true;
        } else if (a == L"--slideshow") {
            out.startSlideshow = true;
        } else if (!a.empty() && a[0] != L'-' && out.initialPath.empty()) {
            out.initialPath = a;
        }
    }
    LocalFree(argv);
    return out;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    LaunchArgs args = ParseArgs();

    int exitCode = 0;
    {
        App app;
        if (app.Init(hInst, args)) {
            exitCode = app.Run();
        } else {
            MessageBoxW(nullptr, L"ViXR の初期化に失敗しました。", L"ViXR", MB_ICONERROR);
            exitCode = 1;
        }
        app.Shutdown();
    }

    if (SUCCEEDED(comHr)) CoUninitialize();
    return exitCode;
}
