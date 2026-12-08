// WTLHelper.cpp : Defines the functions for the static library.
//

#include "pch.h"
#include "WTLHelper.h"

#include <detours/detours.h>

#include "DarkMode/DarkModeSubclass.h"
#include "CustomHeader2.h"
#include "CustomDateTimePicker.h"
#include "CustomMonthCalendar.h"
#include "IconHelper.h"
#include "DpiHelper.h"
#include "CustomCheckAclUI.h"
#include <tuple>

static DarkModeKind g_DarkModeType { DarkModeKind::Unknown };
// the hook is per thread (InitDarkMode's, and InitThread's for other UI threads), and so is its suspension
static thread_local HHOOK g_hHook;
static thread_local bool g_HookWanted;	// the thread installed the hook; SuspendHook/ResumeHook remove and reinstall it
static thread_local int g_SuspendCount;

SuspendResumeHook::SuspendResumeHook() {
	WTLHelper::SuspendHook();
}

SuspendResumeHook::~SuspendResumeHook() {
	WTLHelper::ResumeHook();
}

// A tooltip is a popup: ApplyMode's child windows don't include it, so the tooltips the controls make (theirs, not a
// list view's or a toolbar's, which darkmodelib reaches through their owners) stayed light in dark mode. They get the
// mode's theme when they're made and on every switch.
static void ThemeTooltip(HWND hwnd) {
	DarkMode::setDarkTooltips(hwnd, static_cast<int>(DarkMode::ToolTipsType::tooltip));
}

static LRESULT CALLBACK OnHook(int code, WPARAM wp, LPARAM lp) {
	if (g_SuspendCount <= 0 && code >= HC_ACTION) {
		auto msg = (CWPRETSTRUCT*)lp;
		if (msg->message == WM_INITDIALOG) {
			DarkMode::setDarkWndNotifySafe(msg->hwnd);
		}
		else if (msg->message == WM_CREATE) {
			auto hwnd = msg->hwnd;
			auto lpcs = (LPCREATESTRUCT)msg->lParam;
			CString name;
			::GetClassName(hwnd, name.GetBufferSetLength(32), 32);

			if (name.CompareNoCase(DATETIMEPICK_CLASS) == 0) {
				::SetWindowTheme(hwnd, L"EXPLORER_DTP", L"");
				DarkMode::setDarkWndNotifySafe(hwnd);
			}
			else if (name.CompareNoCase(MONTHCAL_CLASS) == 0) {
				// SysMonthCal32 has no DarkMode_* visual style; CCustomMonthCalendar
				// strips visual styles and recolors via MCM_SETCOLOR instead.
				auto win = new CCustomMonthCalendar;
				win->SubclassWindow(hwnd);
				DarkMode::setDarkWndNotifySafe(hwnd);
				win->Init();
				return ::CallNextHookEx(nullptr, code, wp, lp);
			}
			if (name.CompareNoCase(L"CHECKLIST_ACLUI") == 0) {
				auto win = new CCustomCheckAclUI;
				win->SubclassWindow(hwnd);
				return ::CallNextHookEx(nullptr, code, wp, lp);
			}

			else if (lpcs->style & WS_CHILD) {
				if (name.CompareNoCase(WC_HEADER) == 0 || name.CompareNoCase("ATL:" WC_HEADER) == 0) {
					auto win = new CCustomHeader2;
					win->SubclassWindow(hwnd);
				}
				DarkMode::setDarkWndNotifySafe(hwnd);
			}
			else if (name.CompareNoCase(TOOLTIPS_CLASS) == 0)
				ThemeTooltip(hwnd);
			else {
				// top-level window
				DarkMode::setWindowEraseBgSubclass(hwnd);
				DarkMode::setWindowMenuBarSubclass(hwnd);
				DarkMode::setDarkWndNotifySafe(hwnd);
			}
		}
	}
	return ::CallNextHookEx(nullptr, code, wp, lp);
}

//
// The color hooks below patch the whole process, but only the threads that theme their windows (InitDarkMode's and
// InitThread's) get the dark colors. A window the system makes on a thread of its own, such as the shell's property
// sheet (SHObjectProperties), isn't themed: with the dark colors it came out light with a black strip behind its tabs.
// SuspendHook doesn't change this: the dialogs shown with the hook suspended still run on a themed thread.
//
static bool UseDarkColors() {
	return g_DarkModeType == DarkModeKind::Dark && g_HookWanted;
}

static decltype(::GetSysColor)* OrgGetSysColor;
static decltype(::GetSysColorBrush)* OrgGetSysColorBrush;

//
// GetSysColorBrush returns brushes that are not the caller's to delete, but a caller that got one can't tell
// that ours are different, and some do delete what they get: the shell's AutoComplete (which starts when the user
// types in a file dialog's File name box) deletes the COLOR_3DFACE brush. If that were the DarkMode library's own
// brush, the library would keep painting with a dead handle and every control created afterwards would come out
// light. So the hook hands out brushes of its own, checked on every call and recreated if they were deleted.
//
static HBRUSH SafeBrush(HBRUSH& brush, COLORREF color) {
	LOGBRUSH lb;
	if (brush && ::GetObjectType(brush) == OBJ_BRUSH && ::GetObject(brush, sizeof(lb), &lb) == sizeof(lb) && lb.lbStyle == BS_SOLID && lb.lbColor == color)
		return brush;
	// a brush that was deleted or is now of another color is not ours to delete (its handle may have been reused)
	return brush = ::CreateSolidBrush(color);
}

HBRUSH WINAPI HookedGetSysColorBrush2(int index) {
	if (!UseDarkColors())
		return OrgGetSysColorBrush(index);

	static HBRUSH windowBrush, faceBrush, textBrush;
	switch (index) {
		case COLOR_WINDOW:
		case COLOR_BACKGROUND:
			return SafeBrush(windowBrush, DarkMode::getBackgroundColor());
		case COLOR_3DFACE:
			return SafeBrush(faceBrush, DarkMode::getCtrlBackgroundColor());
		case COLOR_WINDOWTEXT:
			return SafeBrush(textBrush, DarkMode::getTextColor());
	}
	return OrgGetSysColorBrush(index);
}

COLORREF WINAPI HookedGetSysColor2(int index) {
	if (!UseDarkColors())
		return OrgGetSysColor(index);

	switch (index) {
		case COLOR_WINDOW:
		case COLOR_BACKGROUND:
			return DarkMode::getBackgroundColor();
		case COLOR_3DFACE:
			return DarkMode::getCtrlBackgroundColor();
		case COLOR_WINDOWTEXT:
			return DarkMode::getTextColor();
	}
	return OrgGetSysColor(index);
}

static decltype(::FillRect)* OrgFillRect;

//
// FillRect also accepts a system color index + 1 in place of a brush, which user32 resolves internally,
// bypassing the GetSysColorBrush hook. The font dialog paints its owner drawn font and style lists this way.
//
int WINAPI HookedFillRect(HDC hdc, RECT const* rc, HBRUSH brush) {
	if (UseDarkColors() && (ULONG_PTR)brush > 0 && (ULONG_PTR)brush <= COLOR_MENUBAR + 1)
		brush = HookedGetSysColorBrush2((int)(ULONG_PTR)brush - 1);
	return OrgFillRect(hdc, rc, brush);
}

bool InitHooks() {
	OrgGetSysColor = (decltype(OrgGetSysColor))::GetProcAddress(::GetModuleHandle(L"user32"), "GetSysColor");
	ATLASSERT(OrgGetSysColor);
	OrgGetSysColorBrush = (decltype(OrgGetSysColorBrush))::GetProcAddress(::GetModuleHandle(L"user32"), "GetSysColorBrush");
	ATLASSERT(OrgGetSysColorBrush);
	OrgFillRect = (decltype(OrgFillRect))::GetProcAddress(::GetModuleHandle(L"user32"), "FillRect");
	ATLASSERT(OrgFillRect);

	if (NOERROR != DetourTransactionBegin())
		return false;

	DetourUpdateThread(::GetCurrentThread());
	DetourAttach((PVOID*)&OrgGetSysColor, HookedGetSysColor2);
	DetourAttach((PVOID*)&OrgGetSysColorBrush, HookedGetSysColorBrush2);
	DetourAttach((PVOID*)&OrgFillRect, HookedFillRect);
	auto error = DetourTransactionCommit();
	ATLASSERT(error == NOERROR);
	return error == NOERROR;
}

// the list views' headers, which dmlib paints (its header subclass, so their dividers fall on the lists' column lines),
// in the colors the system's header had (measured): dmlib's own are dimmer (a dark #646464 divider, a light #E5E5E5 one)
static void SetHeaderColors() {
	if (g_DarkModeType == DarkModeKind::Dark) {
		DarkMode::setHeaderBackgroundColor(RGB(0x30, 0x30, 0x30));
		DarkMode::setHeaderTextColor(RGB(0xE0, 0xE0, 0xE0));
	}
	DarkMode::setHeaderEdgeColor(RGB(0xC0, 0xC0, 0xC0));
	DarkMode::updateViewBrushesAndPens();
}

bool WTLHelper::InitDarkMode(DarkModeKind type) {
	g_hHook = ::SetWindowsHookEx(WH_CALLWNDPROCRET, OnHook, nullptr, GetCurrentThreadId());
	g_HookWanted = true;
	g_DarkModeType = type;

	DarkMode::initDarkMode();
	DarkMode::setDarkModeConfigEx(static_cast<UINT>(type));
	DarkMode::setDefaultColors(true);
	SetHeaderColors();
	DarkMode::setColorizeTitleBarConfig(false);

	return InitHooks();
}

void WTLHelper::InitThread() {
	if (!g_HookWanted) {
		g_hHook = ::SetWindowsHookEx(WH_CALLWNDPROCRET, OnHook, nullptr, ::GetCurrentThreadId());
		g_HookWanted = true;
	}
}

void WTLHelper::TermThread() {
	if (g_hHook)
		::UnhookWindowsHookEx(g_hHook);
	g_hHook = nullptr;
	g_HookWanted = false;
}

bool WTLHelper::InitDarkMode() {
	return InitDarkMode(IsSystemInDarkMode() ? DarkModeKind::Dark : DarkModeKind::Classic);
}

DarkModeKind WTLHelper::DarkModeType() noexcept {
	return g_DarkModeType;
}

bool WTLHelper::IsDarkMode() noexcept {
	return g_DarkModeType == DarkModeKind::Dark;
}

bool WTLHelper::IsClassicMode() noexcept {
	return g_DarkModeType == DarkModeKind::Classic;
}

bool WTLHelper::SwitchToMode(DarkModeKind type, HWND hWnd) {
	if (type == DarkModeKind::System)
		type = IsSystemInDarkMode() ? DarkModeKind::Dark : DarkModeKind::Light;

	if (g_DarkModeType == type)
		return false;

	DarkMode::setDarkModeConfigEx(static_cast<UINT>(g_DarkModeType = type));
	DarkMode::setDefaultColors(true);
	SetHeaderColors();
	ApplyMode(hWnd);
	return true;
}

void WTLHelper::ApplyMode(HWND hWnd) {
	if (!hWnd)
		return;
	DarkMode::setDarkTitleBarEx(hWnd, true);
	DarkMode::setChildCtrlsTheme(hWnd);
	// darkmodelib gives a list view the same theme name in both modes ("Explorer", dark allowed or not), and a list
	// view that already has it keeps the old mode's theme data: a selected item went on being drawn light (black text)
	// after switching to dark. A name of the mode's own makes it load the new data
	::EnumChildWindows(hWnd, [](HWND hChild, LPARAM dark) -> BOOL {
		WCHAR className[32];
		if (::GetClassName(hChild, className, _countof(className)) && ::_wcsicmp(className, WC_LISTVIEW) == 0)
			::SetWindowTheme(hChild, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
		return TRUE;
		}, g_DarkModeType == DarkModeKind::Dark);

	// the thread's tooltips (popups, so not among the children)
	::EnumThreadWindows(::GetCurrentThreadId(), [](HWND hTip, LPARAM) -> BOOL {
		WCHAR className[32];
		if (::GetClassName(hTip, className, _countof(className)) && ::_wcsicmp(className, TOOLTIPS_CLASS) == 0)
			ThemeTooltip(hTip);
		return TRUE;
		}, 0);

	CWindow(hWnd).SendMessageToDescendants(ThemeChangedMessage, 0, static_cast<LPARAM>(g_DarkModeType));
	::RedrawWindow(hWnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_FRAME);
}

bool WTLHelper::SwitchToMode(HWND hWnd) {
	return SwitchToMode(DarkModeKind::System, hWnd);
}

void WTLHelper::SetColorTone(ColorTone tone, HWND hWnd) {
	DarkMode::setColorTone(static_cast<int>(tone));
	SetHeaderColors();
	if (hWnd) {
		::RedrawWindow(hWnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_FRAME);
	}
}

ColorTone WTLHelper::GetColorTone() noexcept {
	return static_cast<ColorTone>(DarkMode::getColorTone());
}

bool WTLHelper::InitMenu(CMenuHandle menu, MenuItemData const* items, int count, int size) {
	ATLASSERT(::IsMenu(menu));
	ATLASSERT(size > 0);

	// the item bitmaps, by icon (resource ID or handle), size, background color and checked state; never deleted, as
	// menus don't delete their item bitmaps and these are shared by every menu (a few for each icon: sizes and
	// dark/light, unchecked and checked)
	using Key = std::tuple<int, HICON, int, COLORREF, bool>;
	static std::map<Key, HBITMAP> s_Bitmaps;
	static SRWLOCK s_Lock = SRWLOCK_INIT;

	bool classic = WTLHelper::DarkModeType() == DarkModeKind::Classic;
	auto hBrush = classic ? ::GetSysColorBrush(COLOR_MENU) : DarkMode::getCtrlBackgroundBrush();
	LOGBRUSH lb{};
	::GetObject(hBrush, sizeof(lb), &lb);
	// a checked item's icon stands on a highlighted square, as a pressed toolbar button (the bitmap replaces the check
	// mark, so it has to show the state): the dark mode's hot colors, or a pale version of the system's highlight
	COLORREF checkedFill, checkedEdge;
	if (classic) {
		auto highlight = ::GetSysColor(COLOR_HIGHLIGHT);
		auto blend = [&](int part, int with) { return (part * 3 + with * 7) / 10; };
		checkedFill = RGB(blend(GetRValue(highlight), GetRValue(lb.lbColor)), blend(GetGValue(highlight), GetGValue(lb.lbColor)),
			blend(GetBValue(highlight), GetBValue(lb.lbColor)));
		checkedEdge = highlight;
	}
	else {
		checkedFill = DarkMode::getHotBackgroundColor();
		checkedEdge = DarkMode::getHotEdgeColor();
	}

	CClientDC dc(::GetDesktopWindow());
	CDC mdc;
	CRect rc(0, 0, size, size);
	auto makeBitmap = [&](MenuItemData const& cmd, bool checked) {
		auto& hBitmap = s_Bitmaps[Key(cmd.hIcon ? 0 : cmd.icon, cmd.hIcon, size, lb.lbColor, checked)];
		if (hBitmap)
			return hBitmap;
		if (!mdc)
			mdc.CreateCompatibleDC(dc);
		// a checked item's icon a little smaller, inside the square's edge; resource icons are kept (for each size) too
		int iconSize = checked ? size - 2 : size, offset = (size - iconSize) / 2;
		auto hIcon = cmd.hIcon ? cmd.hIcon : IconHelper::LoadCached(cmd.icon, iconSize);
		ATLASSERT(hIcon);
		CBitmap bmp;
		bmp.CreateCompatibleBitmap(dc, size, size);
		auto hOld = mdc.SelectBitmap(bmp);
		mdc.FillRect(&rc, hBrush);
		if (checked) {
			mdc.FillSolidRect(&rc, checkedEdge);
			CRect inner(rc);
			inner.DeflateRect(1, 1);
			mdc.FillSolidRect(&inner, checkedFill);
		}
		mdc.DrawIconEx(offset, offset, hIcon, iconSize, iconSize);
		mdc.SelectBitmap(hOld);
		hBitmap = bmp.Detach();
		return hBitmap;
	};

	::AcquireSRWLockExclusive(&s_Lock);
	for (int i = 0; i < count; i++) {
		auto& cmd = items[i];
		// Windows shows the checked bitmap while the item is checked
		menu.SetMenuItemBitmaps(cmd.id, MF_BYCOMMAND, makeBitmap(cmd, false), makeBitmap(cmd, true));
	}
	::ReleaseSRWLockExclusive(&s_Lock);
	return true;
}

bool WTLHelper::InitMenu(CMenuHandle menu, MenuItemData const& cmd, int size) {
	return InitMenu(menu, &cmd, 1, size);
}

bool WTLHelper::IsSystemInDarkMode() {
	CRegKey key;
	if (ERROR_SUCCESS != key.Open(HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)", KEY_QUERY_VALUE))
		return false;

	DWORD value;
	return key.QueryDWORDValue(L"AppsUseLightTheme", value) == ERROR_SUCCESS && value == 0;
}

// While a WH_CALLWNDPROCRET hook is installed, every SendMessage on the thread goes through the kernel and a hook
// callback, even when the hook ignores the message. That is costly for message-heavy work such as painting a large
// list view (thousands of notifications), so suspending removes the hook rather than just skipping it.
int WTLHelper::SuspendHook() noexcept {
	if (g_SuspendCount++ == 0 && g_hHook) {
		::UnhookWindowsHookEx(g_hHook);
		g_hHook = nullptr;
	}
	return g_SuspendCount;
}

int WTLHelper::ResumeHook() noexcept {
	if (--g_SuspendCount == 0 && g_HookWanted && !g_hHook)
		g_hHook = ::SetWindowsHookEx(WH_CALLWNDPROCRET, OnHook, nullptr, ::GetCurrentThreadId());
	return g_SuspendCount;
}

bool WTLHelper::SetDarkTone(DarkMode::ColorTone tone, HWND hWnd) {
	DarkMode::setColorTone(static_cast<int>(tone));
	SetHeaderColors();

	if (hWnd) {
		CWindow(hWnd).SendMessageToDescendants(ThemeChangedMessage, 0, static_cast<LPARAM>(g_DarkModeType));
		::RedrawWindow(hWnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_FRAME);
	}
	return true;
}

DarkMode::ColorTone WTLHelper::GetDarkTone() noexcept {
	return static_cast<DarkMode::ColorTone>(DarkMode::getColorTone());
}

bool WTLHelper::InvokeFontDialog(CFontDialog& dlg, HWND hParent) {
	return dlg.DoModal() == IDOK;
}
