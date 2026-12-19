#pragma once

#include <atldlgs.h>
#include "SizeGrip.h"
#include "DpiHelper.h"

//
// property sheet the user can resize (not for wizards).
// The tab control stretches, the visible buttons stay centered along the bottom,
// and the active page fills the tab's display area (the sheet sizes other pages to it when it shows them).
// A page lays out its own controls (e.g. with CDynamicDialogLayout or CDialogResize).
// TBase is the sheet implementation to build on, so it composes with other sheet impls, e.g.
//   class CMySheet : public CResizablePropertySheetImpl<CMySheet> {};
// A derived class that defines OnSheetInitialized must call the base version.
//
template<typename T, typename TBase = CPropertySheetImpl<T>>
class CResizablePropertySheetImpl : public TBase {
public:
	using TBase::TBase;

	BEGIN_MSG_MAP(CResizablePropertySheetImpl)
		MESSAGE_HANDLER(WM_SHOWWINDOW, OnShowWindow)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_GETMINMAXINFO, OnGetMinMaxInfo)
		MESSAGE_HANDLER(WM_DPICHANGED, OnDpiChanged)
		MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
		CHAIN_MSG_MAP(TBase)
	END_MSG_MAP()

	//
	// the sheet's (window) size, to restore a size the user gave it: set before the sheet is shown (it's applied
	// once the sheet has laid itself out, never smaller than the sheet needs); after the sheet is closed, its last size
	//
	// dpi: the DPI the size is for (GetSizeDpi when it was saved); 0 means the size is used as is
	void SetSize(CSize const& size, UINT dpi = 0) {
		m_Size = size;
		m_SizeDpi = dpi;
	}

	CSize GetSize() const {
		return m_Size;
	}

	// the DPI of the size GetSize returns
	UINT GetSizeDpi() const {
		return m_SizeDpi;
	}

	//
	// the sizing border must be part of the sheet's dialog template;
	// adding WS_THICKFRAME after creation does not make the sheet resizable
	//
	static int CALLBACK PropSheetCallback(HWND hWnd, UINT msg, LPARAM lParam) {
		if (msg == PSCB_PRECREATE && lParam) {
			auto dlgEx = reinterpret_cast<ATL::_DialogSplitHelper::DLGTEMPLATEEX*>(lParam);
			if (dlgEx->signature == 0xFFFF)
				dlgEx->style |= WS_THICKFRAME | WS_CLIPCHILDREN;
			else
				reinterpret_cast<DLGTEMPLATE*>(lParam)->style |= WS_THICKFRAME | WS_CLIPCHILDREN;
		}
		return TBase::PropSheetCallback(hWnd, msg, lParam);
	}

	void OnSheetInitialized() {
		TBase::OnSheetInitialized();
		ATLASSERT((static_cast<T*>(this)->m_psh.dwFlags & (PSH_WIZARD | PSH_WIZARD97 | PSH_AEROWIZARD)) == 0);
	}

protected:
	//
	// the sheet sizes itself and arranges its buttons only after PSCB_INITIALIZED,
	// so the layout is captured when the sheet is first shown; WM_SIZE is ignored until then
	//
	LRESULT OnShowWindow(UINT, WPARAM wp, LPARAM, BOOL& bHandled) {
		bHandled = FALSE;
		if (wp && m_Controls.empty())
			InitLayout();
		return 0;
	}

	void InitLayout() {
		auto pT = static_cast<T*>(this);
		CRect client;
		pT->GetClientRect(&client);
		m_ClientSize = client.Size();

		CRect window;
		pT->GetWindowRect(&window);
		m_MinSize = window.Size();

		HWND hTab = pT->GetTabControl();
		for (CWindow child = pT->GetWindow(GW_CHILD); child; child = child.GetWindow(GW_HWNDNEXT)) {
			WCHAR className[16];
			// pages are dialogs, they are resized separately
			if (::GetClassName(child, className, _countof(className)) && ::wcscmp(className, L"#32770") == 0)
				continue;
			m_Controls.push_back({ child, child == hTab });
		}

		//
		// remember the page margins inside the tab's display area
		//
		if (CWindow page = pT->GetActivePage(); page) {
			auto display = GetPageArea(CRect());
			CRect rcPage;
			page.GetWindowRect(&rcPage);
			pT->ScreenToClient(&rcPage);
			m_PageMargins.SetRect(rcPage.left - display.left, rcPage.top - display.top,
				display.right - rcPage.right, display.bottom - rcPage.bottom);
		}

		m_SizeGrip.CreateGrip(pT->m_hWnd);

		// on a DPI change the sheet sizes and lays itself out (see OnDpiChanged); the dialog manager only scales the fonts
		m_Dpi = DpiHelper::GetDpi(pT->m_hWnd);
		::SetDialogDpiChangeBehavior(pT->m_hWnd, DDC_DISABLE_RESIZE | DDC_DISABLE_CONTROL_RELAYOUT, DDC_DISABLE_RESIZE | DDC_DISABLE_CONTROL_RELAYOUT);

		Layout(client.Size());

		if (m_SizeDpi && m_SizeDpi != m_Dpi) {
			m_Size = DpiHelper::Scale(m_Size, m_Dpi, m_SizeDpi);
			m_SizeDpi = m_Dpi;
		}
		if (m_Size.cx > 0 && m_Size.cy > 0) {
			// around the same center (the sheet is placed before it's shown), inside the monitor's work area;
			// the WM_SIZE lays out the controls
			MONITORINFO mi{ sizeof(mi) };
			::GetMonitorInfo(::MonitorFromWindow(pT->m_hWnd, MONITOR_DEFAULTTONEAREST), &mi);
			CRect work(mi.rcWork);
			int cx = (std::min)((int)(std::max)(m_Size.cx, m_MinSize.cx), work.Width());
			int cy = (std::min)((int)(std::max)(m_Size.cy, m_MinSize.cy), work.Height());
			auto center = window.CenterPoint();
			int x = (std::max)(work.left, (std::min)(center.x - cx / 2, work.right - cx));
			int y = (std::max)(work.top, (std::min)(center.y - cy / 2, work.bottom - cy));
			pT->SetWindowPos(nullptr, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
		}
	}

	LRESULT OnDestroy(UINT, WPARAM, LPARAM, BOOL& bHandled) {
		bHandled = FALSE;
		CRect window;
		static_cast<T*>(this)->GetWindowRect(&window);
		m_Size = window.Size();
		m_SizeDpi = m_Dpi;
		return 0;
	}

	//
	// the sheet moved to a monitor with another DPI (or the DPI of its monitor changed). It takes the rectangle Windows suggests,
	// and the controls keep their distances from the edges they follow, scaled to the new DPI
	//
	LRESULT OnDpiChanged(UINT msg, WPARAM wp, LPARAM lp, BOOL& bHandled) {
		if (m_Controls.empty()) {
			bHandled = FALSE;
			return 0;
		}

		auto pT = static_cast<T*>(this);
		UINT dpi = LOWORD(wp), oldDpi = m_Dpi;
		m_Dpi = dpi;

		CRect oldClient;
		pT->GetClientRect(&oldClient);
		std::vector<CRect> rects;
		rects.reserve(m_Controls.size());
		for (auto& c : m_Controls) {
			CRect rc;
			::GetWindowRect(c.hWnd, &rc);
			pT->ScreenToClient(&rc);
			rects.push_back(rc);
		}

		auto result = pT->DefWindowProc(msg, wp, lp);	// the fonts

		// the minimum size for the new DPI before the sheet takes the suggested rectangle: WM_GETMINMAXINFO would
		// keep a sheet moving to a lower DPI at the old (larger) minimum
		auto scale = [&](int value) { return DpiHelper::Scale(value, dpi, oldDpi); };
		m_MinSize = DpiHelper::Scale(m_MinSize, dpi, oldDpi);
		m_PageMargins = DpiHelper::Scale(m_PageMargins, dpi, oldDpi);

		m_InDpiChange = true;
		auto suggested = reinterpret_cast<RECT const*>(lp);
		pT->SetWindowPos(nullptr, suggested, SWP_NOZORDER | SWP_NOACTIVATE);
		m_InDpiChange = false;

		CRect client;
		pT->GetClientRect(&client);
		auto hdwp = ::BeginDeferWindowPos((int)m_Controls.size());
		for (size_t i = 0; i < m_Controls.size(); i++) {
			auto& rc = rects[i];
			CRect rcNew;
			if (m_Controls[i].Stretch) {
				// the tab control: its margins from the edges
				rcNew.SetRect(scale(rc.left), scale(rc.top), client.right - scale(oldClient.right - rc.right), client.bottom - scale(oldClient.bottom - rc.bottom));
			}
			else {
				// a button: its distance from the bottom (the buttons are centered by Layout)
				int bottom = client.bottom - scale(oldClient.bottom - rc.bottom);
				rcNew.SetRect(scale(rc.left), bottom - scale(rc.Height()), scale(rc.right), bottom);
			}
			hdwp = ::DeferWindowPos(hdwp, m_Controls[i].hWnd, nullptr, rcNew.left, rcNew.top, rcNew.Width(), rcNew.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
		}
		::EndDeferWindowPos(hdwp);

		m_ClientSize = client.Size();
		Layout(client.Size());
		ResizePage(pT->GetActivePage());
		pT->Invalidate();
		return result;
	}

	LRESULT OnSize(UINT, WPARAM wp, LPARAM lp, BOOL& bHandled) {
		bHandled = FALSE;
		if (m_Controls.empty() || m_InDpiChange || wp == SIZE_MINIMIZED)
			return 0;

		auto pT = static_cast<T*>(this);
		Layout(CSize(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)));
		ResizePage(pT->GetActivePage());
		Repaint();
		return 0;
	}

	LRESULT OnGetMinMaxInfo(UINT, WPARAM, LPARAM lp, BOOL& bHandled) {
		if (m_MinSize.cx > 0) {
			auto mmi = reinterpret_cast<MINMAXINFO*>(lp);
			mmi->ptMinTrackSize.x = m_MinSize.cx;
			mmi->ptMinTrackSize.y = m_MinSize.cy;
		}
		bHandled = FALSE;
		return 0;
	}

private:
	//
	// the sheet, its page and all their controls, now: a control that's moved takes its pixels along (a list its scroll
	// bars, a button its edges) over the controls next to it, and what isn't painted before the next size stays there
	//
	void Repaint() {
		static_cast<T*>(this)->RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
	}

	//
	// the tab control stretches; the buttons move with the bottom edge
	// and the visible ones are kept centered horizontally as a group.
	// Positions are taken from the controls' current rectangles, relative to the last client size
	//
	void Layout(CSize const& size) {
		auto pT = static_cast<T*>(this);
		int dx = size.cx - m_ClientSize.cx, dy = size.cy - m_ClientSize.cy;
		m_ClientSize = size;

		std::vector<CRect> rects;
		rects.reserve(m_Controls.size());
		CRect buttons;
		for (auto& c : m_Controls) {
			CRect rc;
			::GetWindowRect(c.hWnd, &rc);
			pT->ScreenToClient(&rc);
			rects.push_back(rc);
			// the sheet itself may not be visible yet, so check the button's own style
			if (!c.Stretch && (::GetWindowLongPtr(c.hWnd, GWL_STYLE) & WS_VISIBLE))
				buttons.UnionRect(&buttons, &rc);
		}
		int buttonsDx = buttons.IsRectEmpty() ? 0 : (size.cx - buttons.Width()) / 2 - buttons.left;

		auto hdwp = ::BeginDeferWindowPos((int)m_Controls.size() + 1);
		for (size_t i = 0; i < m_Controls.size(); i++) {
			auto& c = m_Controls[i];
			auto& rc = rects[i];
			if (c.Stretch) {
				rc.right += dx;
				rc.bottom += dy;
			}
			else {
				rc.OffsetRect(buttonsDx, dy);
			}
			hdwp = ::DeferWindowPos(hdwp, c.hWnd, nullptr, rc.left, rc.top, rc.Width(), rc.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
		}
		if (m_SizeGrip) {
			CRect rc;
			m_SizeGrip.GetClientRect(&rc);
			hdwp = ::DeferWindowPos(hdwp, m_SizeGrip, nullptr, size.cx - rc.Width(), size.cy - rc.Height(), 0, 0,
				SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		}
		::EndDeferWindowPos(hdwp);
	}

	CRect GetPageArea(CRect const& margins) const {
		auto pT = static_cast<T const*>(this);
		CTabCtrl tabs(pT->GetTabControl());
		CRect rc;
		tabs.GetWindowRect(&rc);
		pT->ScreenToClient(&rc);
		tabs.AdjustRect(FALSE, &rc);
		rc.DeflateRect(&margins);
		return rc;
	}

	void ResizePage(HWND hPage) {
		if (hPage == nullptr || m_Controls.empty())
			return;
		auto rc = GetPageArea(m_PageMargins);
		::SetWindowPos(hPage, nullptr, rc.left, rc.top, rc.Width(), rc.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
	}

	struct ControlInfo {
		HWND hWnd;
		bool Stretch;
	};
	std::vector<ControlInfo> m_Controls;
	CSizeGrip m_SizeGrip;
	CSize m_ClientSize, m_MinSize;
	CSize m_Size;		// to restore when shown; the last size once destroyed
	CRect m_PageMargins;
	UINT m_SizeDpi{ 0 };	// the DPI of m_Size (0: unknown)
	UINT m_Dpi{ USER_DEFAULT_SCREEN_DPI };	// the DPI the layout is for
	bool m_InDpiChange{ false };
};

class CResizablePropertySheet : public CResizablePropertySheetImpl<CResizablePropertySheet> {
public:
	using CResizablePropertySheetImpl::CResizablePropertySheetImpl;
};
