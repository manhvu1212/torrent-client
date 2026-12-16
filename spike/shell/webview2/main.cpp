// Minimal WebView2 window: shell-webview2.exe <url> <user-data-dir>
#include <windows.h>
#include <shellapi.h>
#include <wrl.h>
#include <string>
#include "WebView2.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

static ComPtr<ICoreWebView2Controller> controller;

static void fail(wchar_t const* what, HRESULT hr)
{
	std::wstring const text = std::wstring(what) + L" failed: " + std::to_wstring(static_cast<unsigned long>(hr));
	MessageBoxW(nullptr, text.c_str(), L"shell-webview2", MB_ICONERROR);
	PostQuitMessage(1);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
	if (m == WM_SIZE && controller) { RECT r; GetClientRect(h, &r); controller->put_Bounds(r); return 0; }
	if (m == WM_DESTROY) { if (controller) controller->Close(); controller.Reset(); PostQuitMessage(0); return 0; }
	return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (argc < 3) return 64;
	std::wstring const url = argv[1], data = argv[2];
	LocalFree(argv);

	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
	WNDCLASSW wc{};
	wc.lpfnWndProc = wnd_proc;
	wc.hInstance = inst;
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	wc.lpszClassName = L"tc-shell";
	RegisterClassW(&wc);
	HWND const hwnd = CreateWindowW(wc.lpszClassName, L"shell-webview2", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
		1200, 800, nullptr, nullptr, inst, nullptr);
	ShowWindow(hwnd, show);

	HRESULT const hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, data.c_str(), nullptr,
		Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([=](HRESULT r, ICoreWebView2Environment* env) -> HRESULT {
			if (FAILED(r)) { fail(L"environment", r); return r; }
			return env->CreateCoreWebView2Controller(hwnd,
				Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([=](HRESULT c, ICoreWebView2Controller* ctl) -> HRESULT {
					if (FAILED(c)) { fail(L"controller", c); return c; }
					controller = ctl;
					RECT b; GetClientRect(hwnd, &b);
					controller->put_Bounds(b);
					ComPtr<ICoreWebView2> view;
					controller->get_CoreWebView2(&view);
					return view->Navigate(url.c_str());
				}).Get());
		}).Get());
	if (FAILED(hr)) fail(L"start", hr);

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
	return static_cast<int>(msg.wParam);
}
