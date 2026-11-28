// ==WindhawkMod==
// @id              better-desktop
// @name            Better Desktop
// @description     Mejora la vista y organización de los elementos del escritorio
// @version         0.3
// @author          Carlos Flores
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lcomctl32 -luxtheme -lshell32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Better Desktop

Versión 0.3:

* Mostrar u ocultar los nombres de los elementos del escritorio.
* Quitar la capa de acceso directo (flecha o recuadro) de los iconos del
  escritorio, sin modificar el Registro.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- showLabels: true
  $name: Mostrar nombres
  $description: Muestra el texto bajo cada elemento del escritorio
- hideShortcutOverlay: true
  $name: Quitar recuadro de accesos directos
  $description: >-
    No dibuja la flecha o el recuadro que marca los accesos directos del
    escritorio
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>

#include <commctrl.h>
#include <shlobj.h>
#include <uxtheme.h>

#include <atomic>
#include <cstring>

std::atomic<bool> g_showLabels{true};
std::atomic<bool> g_hideShortcutOverlay{true};
std::atomic<bool> g_imageListHooked{false};

// Bits de fStyle que corresponden a la capa de acceso directo.
UINT g_linkOverlayStyle = INDEXTOOVERLAYMASK(2);

// Solo es true mientras el hilo está pintando la lista del escritorio.
thread_local bool g_paintingDesktop = false;

bool HasClass(HWND hWnd, PCWSTR name) {
    WCHAR buffer[64];
    return hWnd && GetClassName(hWnd, buffer, ARRAYSIZE(buffer)) &&
           _wcsicmp(buffer, name) == 0;
}

// La lista de iconos del escritorio: Progman|WorkerW > SHELLDLL_DefView >
// SysListView32.
bool IsDesktopListView(HWND hWnd) {
    if (!HasClass(hWnd, L"SysListView32")) {
        return false;
    }

    HWND defView = GetAncestor(hWnd, GA_PARENT);
    if (!HasClass(defView, L"SHELLDLL_DefView")) {
        return false;
    }

    HWND top = GetAncestor(defView, GA_PARENT);
    return HasClass(top, L"Progman") || HasClass(top, L"WorkerW");
}

BOOL CALLBACK FindDesktopListViewProc(HWND hWnd, LPARAM lParam) {
    DWORD processId = 0;
    GetWindowThreadProcessId(hWnd, &processId);
    if (processId != GetCurrentProcessId()) {
        return TRUE;
    }

    HWND defView = FindWindowEx(hWnd, nullptr, L"SHELLDLL_DefView", nullptr);
    HWND listView =
        defView ? FindWindowEx(defView, nullptr, L"SysListView32", nullptr)
                : nullptr;
    if (!listView || !IsDesktopListView(listView)) {
        return TRUE;
    }

    *reinterpret_cast<HWND*>(lParam) = listView;
    return FALSE;
}

HWND FindDesktopListView() {
    HWND result = nullptr;
    EnumWindows(FindDesktopListViewProc, reinterpret_cast<LPARAM>(&result));
    return result;
}

// El escritorio dibuja sus iconos con la interfaz COM de la lista de imágenes.
using ImageListDraw_t = HRESULT(STDMETHODCALLTYPE*)(void*,
                                                    IMAGELISTDRAWPARAMS*);
ImageListDraw_t ImageListDraw_Original;
HRESULT STDMETHODCALLTYPE ImageListDraw_Hook(void* self,
                                             IMAGELISTDRAWPARAMS* params) {
    IMAGELISTDRAWPARAMS copy{};
    if (g_paintingDesktop && g_hideShortcutOverlay && params &&
        params->cbSize <= sizeof(copy) &&
        (params->fStyle & ILD_OVERLAYMASK) == g_linkOverlayStyle) {
        // Se modifica una copia para no alterar los datos de quien llama.
        memcpy(&copy, params, params->cbSize);
        copy.fStyle &= ~ILD_OVERLAYMASK;
        params = &copy;
    }

    return ImageListDraw_Original(self, params);
}

// La lista de imágenes puede no existir todavía al cargar el mod, así que se
// engancha en el primer pintado.
void HookImageList(HWND listView) {
    if (g_imageListHooked) {
        return;
    }

    auto imageList = reinterpret_cast<void***>(
        SendMessage(listView, LVM_GETIMAGELIST, LVSIL_NORMAL, 0));
    if (!imageList || g_imageListHooked.exchange(true)) {
        return;
    }

    // Draw es el método 8 de la tabla de IImageList.
    WindhawkUtils::SetFunctionHook(
        reinterpret_cast<ImageListDraw_t>((*imageList)[8]), ImageListDraw_Hook,
        &ImageListDraw_Original);
    Wh_ApplyHookOperations();
}

LRESULT CALLBACK DesktopListViewProc(HWND hWnd,
                                     UINT uMsg,
                                     WPARAM wParam,
                                     LPARAM lParam,
                                     DWORD_PTR dwRefData) {
    if (uMsg == WM_PAINT || uMsg == WM_PRINTCLIENT) {
        HookImageList(hWnd);

        bool previous = g_paintingDesktop;
        g_paintingDesktop = true;
        LRESULT result = DefSubclassProc(hWnd, uMsg, wParam, lParam);
        g_paintingDesktop = previous;
        return result;
    }

    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

void Redraw(HWND listView) {
    if (listView) {
        InvalidateRect(listView, nullptr, TRUE);
    }
}

bool ShouldHideText() {
    return g_paintingDesktop && !g_showLabels;
}

using DrawTextW_t = decltype(&DrawTextW);
DrawTextW_t DrawTextW_Original;
int WINAPI DrawTextW_Hook(HDC hdc,
                          LPCWSTR text,
                          int length,
                          LPRECT rect,
                          UINT format) {
    // Las llamadas de medición (DT_CALCRECT) pasan para no alterar el diseño.
    if (ShouldHideText() && !(format & DT_CALCRECT)) {
        return 1;
    }

    return DrawTextW_Original(hdc, text, length, rect, format);
}

using DrawThemeTextEx_t = decltype(&DrawThemeTextEx);
DrawThemeTextEx_t DrawThemeTextEx_Original;
HRESULT WINAPI DrawThemeTextEx_Hook(HTHEME theme,
                                    HDC hdc,
                                    int part,
                                    int state,
                                    LPCWSTR text,
                                    int length,
                                    DWORD flags,
                                    LPRECT rect,
                                    const DTTOPTS* options) {
    if (ShouldHideText() && !(flags & DT_CALCRECT)) {
        return S_OK;
    }

    return DrawThemeTextEx_Original(theme, hdc, part, state, text, length,
                                    flags, rect, options);
}

using CreateWindowExW_t = decltype(&CreateWindowExW);
CreateWindowExW_t CreateWindowExW_Original;
HWND WINAPI CreateWindowExW_Hook(DWORD exStyle,
                                 LPCWSTR className,
                                 LPCWSTR windowName,
                                 DWORD style,
                                 int x,
                                 int y,
                                 int width,
                                 int height,
                                 HWND parent,
                                 HMENU menu,
                                 HINSTANCE instance,
                                 PVOID param) {
    HWND hWnd = CreateWindowExW_Original(exStyle, className, windowName, style,
                                         x, y, width, height, parent, menu,
                                         instance, param);
    if (hWnd && IsDesktopListView(hWnd)) {
        WindhawkUtils::SetWindowSubclassFromAnyThread(hWnd,
                                                      DesktopListViewProc, 0);
    }

    return hWnd;
}

void LoadSettings() {
    g_showLabels = Wh_GetIntSetting(L"showLabels") != 0;
    g_hideShortcutOverlay = Wh_GetIntSetting(L"hideShortcutOverlay") != 0;
}

BOOL Wh_ModInit() {
    LoadSettings();

    // 0x0FFFFFFE es IDO_SHGIOI_LINK, la capa de acceso directo.
    int linkOverlay = SHGetIconOverlayIndexW(nullptr, 0x0FFFFFFE);
    if (linkOverlay > 0) {
        g_linkOverlayStyle = INDEXTOOVERLAYMASK(linkOverlay);
    }

    WindhawkUtils::SetFunctionHook(CreateWindowExW, CreateWindowExW_Hook,
                                   &CreateWindowExW_Original);
    WindhawkUtils::SetFunctionHook(DrawTextW, DrawTextW_Hook,
                                   &DrawTextW_Original);
    WindhawkUtils::SetFunctionHook(DrawThemeTextEx, DrawThemeTextEx_Hook,
                                   &DrawThemeTextEx_Original);

    return TRUE;
}

void Wh_ModAfterInit() {
    if (HWND listView = FindDesktopListView()) {
        WindhawkUtils::SetWindowSubclassFromAnyThread(listView,
                                                      DesktopListViewProc, 0);
        Redraw(listView);
    }
}

void Wh_ModUninit() {
    if (HWND listView = FindDesktopListView()) {
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(listView,
                                                         DesktopListViewProc);
        Redraw(listView);
    }
}

void Wh_ModSettingsChanged() {
    LoadSettings();
    Redraw(FindDesktopListView());
}
