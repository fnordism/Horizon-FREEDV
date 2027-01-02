//==========================================================================
// Name:            topFrame.cpp
//
// Purpose:         Implements simple wxWidgets application with GUI.
// Created:         Apr. 9, 2012
// Authors:         David Rowe, David Witten
//
// License:
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 3,
//  as published by the Free Software Foundation.  This program is
//  distributed in the hope that it will be useful, but WITHOUT ANY
//  WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public
//  License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, see <http://www.gnu.org/licenses/>.
//
//==========================================================================

#include <map>
#include <memory>
#include <set>

#include <wx/dcbuffer.h>
#include <wx/simplebook.h>
#include <wx/graphics.h>
#include <wx/regex.h>
#include <wx/wrapsizer.h>
#include <wx/aui/tabmdi.h>
#include <wx/numformatter.h>
#include <wx/listctrl.h>

#include "gui/util/HorizonPalette.h"
#include "gui/util/HorizonToolTips.h"
#include "gui/util/HorizonPreferences.h"
#include "main.h"
#include "gui/controls/PropagationStrip.h"
#include "topFrame.h"
#include "gui/util/FrequencyOps.h"
#include <wx/scrolwin.h>
#include "gui/dialogs/QrzPanel.h"
#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#include <commctrl.h>
#endif
#include "defines.h"

#if !wxCHECK_VERSION(3, 3, 0)
#include <set>
#endif // !wxCHECK_VERSION(3, 3, 0)

#include "gui/util/NameOverrideAccessible.h"
#include "gui/util/LabelOverrideAccessible.h"
#include "gui/util/PopupMenuWrapper.h"
#include "gui/util/HorizonAssets.h"
#include <wx/hyperlink.h>
#include <cstring>
#include "util/logging/ulog.h"

#if defined(__WXGTK__) && defined(HAS_GTK3)
#include <gtk/gtk.h>
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#endif // GDK_WINDOWING_WAYLAND
#endif // defined(__WXGTK__) && defined(HAS_GTK3)

namespace
{
class HorizonEqSlider final : public wxSlider
{
public:
    explicit HorizonEqSlider(wxWindow* parent) : wxSlider(parent, wxID_ANY, 0, -200, 200)
    {
#ifndef __WXMSW__
        SetForegroundColour(HorizonPalette::PttAmber);
#endif
    }

#ifdef __WXMSW__
protected:
    bool MSWOnNotify(int id, WXLPARAM param, WXLPARAM* result) override
    {
        const auto* header = reinterpret_cast<const NMHDR*>(param);
        if (header->code == NM_CUSTOMDRAW)
        {
            const auto* draw = reinterpret_cast<const NMCUSTOMDRAW*>(param);
            if (draw->dwDrawStage == CDDS_PREPAINT)
            {
                *result = CDRF_NOTIFYITEMDRAW;
                return true;
            }
            if (draw->dwDrawStage == CDDS_ITEMPREPAINT && draw->dwItemSpec == TBCD_THUMB)
            {
                const auto colour = HorizonPalette::PttAmber;
                const auto& rect = draw->rc;
                const auto context = draw->hdc;
                const int state = SaveDC(context);
                if (!state) return wxSlider::MSWOnNotify(id, param, result);
                SelectObject(context, GetStockObject(DC_BRUSH));
                SelectObject(context, GetStockObject(NULL_PEN));
                SetDCBrushColor(context, RGB(colour.Red(), colour.Green(), colour.Blue()));
                RoundRect(context, rect.left, rect.top, rect.right, rect.bottom, FromDIP(3), FromDIP(3));
                RestoreDC(context, state);
                *result = CDRF_SKIPDEFAULT;
                return true;
            }
        }
        return wxSlider::MSWOnNotify(id, param, result);
    }
#endif
};
}

RadioSection::RadioSection(wxWindow* parent, const wxString& title, int orientation, bool compact)
    : wxPanel(parent)
{
    SetBackgroundColour(HorizonPalette::Card);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    title_ = new wxStaticText(this, wxID_ANY, wxControl::GetLabelText(title));
    title_->SetFont(title_->GetFont().Bold());
    title_->SetForegroundColour(HorizonPalette::Muted);
    const int padding = FromDIP(compact || HorizonPreferences::Enabled("Compact") ? 1 : 2);
    headingRow_ = new wxBoxSizer(wxHORIZONTAL);
    headingRow_->Add(title_, 1, wxALIGN_CENTER_VERTICAL);
    layout->Add(headingRow_, 0, wxEXPAND | wxALL, padding);
    auto* divider = new wxPanel(this);
    divider->SetBackgroundColour(HorizonPalette::Border);
    divider->SetMinSize(FromDIP(wxSize(1, 1)));
    layout->Add(divider, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(4));
    content_ = new wxBoxSizer(orientation);
    layout->Add(content_, 1, wxEXPAND | wxALL, padding);
    SetSizer(layout);
    wxPanel::SetLabel(title);
}

void RadioSection::SetLabel(const wxString& title)
{
    wxPanel::SetLabel(title);
    title_->SetLabelText(wxControl::GetLabelText(title));
    Layout();
}

void TopFrame::SetModemControlColors(bool running, bool analog)
{
    const wxColour inactive("#395B82");
    const wxColour active("#8CE3AE");
    const bool digital = running && !analog;
    m_togBtnOnOff->SetBackgroundColour(running ? active : inactive);
    m_togBtnAnalog->SetBackgroundColour(digital ? active : inactive);
#if !defined(__APPLE__)
    m_togBtnOnOff->SetForegroundColour(running ? HorizonPalette::Banner : HorizonPalette::Text);
    m_togBtnAnalog->SetForegroundColour(digital ? HorizonPalette::Banner : HorizonPalette::Text);
#endif
    m_togBtnOnOff->Refresh();
    m_togBtnAnalog->Refresh();
}

SnrAlternative::SnrAlternative(wxWindow* parent) : wxPanel(parent)
{
    SetName("main.alternativeSNR");
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &SnrAlternative::Paint, this);
    Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent& event) { UpdateTooltip(); event.Skip(); });
}

void SnrAlternative::SelectGraph(bool graph)
{
    graph_ = graph;
    SetLabel(graph ? _("30-second SNR history") : _("Large SNR readout"));
    UpdateTooltip();
    Refresh(false);
}

void SnrAlternative::ClearHistory()
{
    history_.Clear();
    UpdateTooltip();
    Refresh(false);
}

void SnrAlternative::UpdateEstimate(const wxString& label, float db)
{
    const bool sampled = history_.Update(SnrHistory::Clock::now(), db);
    const bool changed = label != label_;
    if (changed) label_ = label;
    if (IsShown() && (changed || sampled))
    {
        if (sampled) UpdateTooltip();
        Refresh(false);
    }
}

void SnrAlternative::UpdateTooltip()
{
    const auto range = history_.Range(SnrHistory::Clock::now());
    const auto tip = range ? wxString::Format(_("Past 30 s  |  Min %.1f dB  |  Max %.1f dB"),
        range->first, range->second) : _("No synchronized SNR samples in the past 30 seconds.");
    if (GetToolTipText() != tip) SetToolTip(tip);
}

void SnrAlternative::Paint(wxPaintEvent&)
{
    using namespace HorizonPalette;
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(Card));
    dc.Clear();
    const wxSize size = GetClientSize();
    if (!graph_)
    {
        auto font = GetFont().Bold();
        font.SetPointSize(font.GetPointSize() + 13);
        dc.SetFont(font);
        dc.SetTextForeground(PttAmber);
        if (dc.GetTextExtent(label_).x > size.x - FromDIP(6))
            dc.SetFont(GetFont().Bold().Larger());
        auto extent = dc.GetTextExtent(label_);
        dc.DrawText(label_, std::max(0, (size.x - extent.x) / 2), std::max(0, (size.y - extent.y) / 2));
        return;
    }
    const int margin = FromDIP(4);
    const auto now = SnrHistory::Clock::now();
    const auto range = history_.Range(now);
    dc.SetTextForeground(Muted);
    if (range)
        dc.DrawText(wxString::Format(_("Min %.0f / Max %.0f dB"), range->first, range->second), margin, 0);
    else
        dc.DrawText(label_, margin, 0);
    const wxRect plot(margin, dc.GetCharHeight() + margin,
        std::max(0, size.x - 2 * margin), std::max(0, size.y - dc.GetCharHeight() - 2 * margin));
    if (plot.IsEmpty()) return;
    dc.SetPen(wxPen(Border));
    dc.SetBrush(wxBrush(Well));
    dc.DrawRectangle(plot);
    if (!range) return;
    const auto lo = std::min(-10.f, range->first - 1);
    const auto hi = std::max(25.f, range->second + 1);
    std::optional<wxPoint> previous;
    dc.SetPen(wxPen(PttAmber, FromDIP(2)));
    for (const auto& sample : history_.Points())
    {
        if (!sample.db || sample.time < now - SnrHistory::Window)
        {
            previous.reset();
            continue;
        }
        const double age = std::chrono::duration<double>(now - sample.time).count();
        const auto x = plot.x + int((1.0 - age / SnrHistory::Window.count()) * (plot.width - 1));
        const auto y = plot.GetBottom() - int((*sample.db - lo) / (hi - lo) * (plot.height - 1));
        if (previous) dc.DrawLine(*previous, wxPoint(x, y));
        else dc.DrawPoint(x, y);
        previous = wxPoint(x, y);
    }
}

HorizonSnrGauge::HorizonSnrGauge(wxWindow* parent) : wxPanel(parent)
{
    SetMinSize(FromDIP(wxSize(135, 15)));
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(HorizonPalette::Well));
        dc.Clear();
        dc.SetPen(wxPen(HorizonPalette::Border));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(GetClientRect());
        auto fill = GetClientRect().Deflate(1);
        fill.width = fill.width * value_ / 45;
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(HorizonPalette::PttAmber));
        if (fill.width > 0) dc.DrawRectangle(fill);
    });
}

void HorizonSnrGauge::SetValue(int value)
{
    if (value_ == value) return;
    value_ = std::clamp(value, 0, 45);
    Refresh(false);
}

extern int g_playFileToMicInEventId;

wxPoint LeftOffsetContextMenuPosition(wxWindow* btn)
{
#if defined(__WXGTK__) && defined(HAS_GTK3) && defined(GDK_WINDOWING_WAYLAND)
    GdkDisplay* display = gdk_display_get_default();
    if (display != nullptr && GDK_IS_WAYLAND_DISPLAY(display))
    {
        return wxDefaultPosition;
    }
#endif // defined(__WXGTK__) && defined(HAS_GTK3) && defined(GDK_WINDOWING_WAYLAND)

    auto sz = btn->GetSize();
    return wxPoint(-sz.GetWidth() - 25, 0);
}

extern int g_recFileFromRadioEventId;
extern int g_recFileFromDecoderEventId;
extern int g_playFileFromRadioEventId;
extern int g_recFileFromModulatorEventId;
extern int g_txLevel;

#define MIC_SPKR_LEVEL_FORMAT_STR "%s%s"
#define DECIBEL_STR "dB"

#if !wxCHECK_VERSION(3, 3, 0)
// THIS IS VERY MUCH A HACK! wxTabFrame is not in the public interface and should
// not be here, even named as something else. Unfortunately this is needed to get
// the tab state loaded and saved on wxWidgets versions older than 3.3, which lack
// wxAuiNotebook::SaveLayout()/LoadLayout(). Here's hoping this interface remains stable.
//
// (Last retrieved from wxWidgets 3.0.5.1 on August 8, 2023.)
class wxTabFrameOurs : public wxWindow
{
public:

    wxTabFrameOurs()
    {
        m_tabs = NULL;
        m_rect = wxRect(0,0,200,200);
        m_tabCtrlHeight = 20;
    }

    ~wxTabFrameOurs()
    {
        wxDELETE(m_tabs);
    }

    void SetTabCtrlHeight(int h)
    {
        m_tabCtrlHeight = h;
    }

protected:
    void DoSetSize(int x, int y,
                   int width, int height,
                   int WXUNUSED(sizeFlags = wxSIZE_AUTO))
    {
        m_rect = wxRect(x, y, width, height);
        DoSizing();
    }

    void DoGetClientSize(int* x, int* y) const
    {
        *x = m_rect.width;
        *y = m_rect.height;
    }

public:
    bool Show( bool WXUNUSED(show = true) ) { return false; }

    void DoSizing()
    {
        if (!m_tabs)
            return;

        if (m_tabs->IsFrozen() || m_tabs->GetParent()->IsFrozen())
            return;

        m_tab_rect = wxRect(m_rect.x, m_rect.y, m_rect.width, m_tabCtrlHeight);
        if (m_tabs->GetFlags() & wxAUI_NB_BOTTOM)
        {
            m_tab_rect = wxRect (m_rect.x, m_rect.y + m_rect.height - m_tabCtrlHeight, m_rect.width, m_tabCtrlHeight);
            m_tabs->SetSize     (m_rect.x, m_rect.y + m_rect.height - m_tabCtrlHeight, m_rect.width, m_tabCtrlHeight);
            m_tabs->SetRect     (wxRect(0, 0, m_rect.width, m_tabCtrlHeight));
        }
        else //TODO: if (GetFlags() & wxAUI_NB_TOP)
        {
            m_tab_rect = wxRect (m_rect.x, m_rect.y, m_rect.width, m_tabCtrlHeight);
            m_tabs->SetSize     (m_rect.x, m_rect.y, m_rect.width, m_tabCtrlHeight);
            m_tabs->SetRect     (wxRect(0, 0,        m_rect.width, m_tabCtrlHeight));
        }
        // TODO: else if (GetFlags() & wxAUI_NB_LEFT){}
        // TODO: else if (GetFlags() & wxAUI_NB_RIGHT){}

        m_tabs->Refresh();
        m_tabs->Update();

        auto& pages = m_tabs->GetPages();
        size_t i, page_count = pages.GetCount();

        for (i = 0; i < page_count; ++i)
        {
            wxAuiNotebookPage& page = pages.Item(i);
            int border_space = m_tabs->GetArtProvider()->GetAdditionalBorderSpace(page.window);

            int height = m_rect.height - m_tabCtrlHeight - border_space;
            if ( height < 0 )
            {
                // avoid passing negative height to wxWindow::SetSize(), this
                // results in assert failures/GTK+ warnings
                height = 0;
            }
            int width = m_rect.width - 2 * border_space;
            if (width < 0)
                width = 0;

            if (m_tabs->GetFlags() & wxAUI_NB_BOTTOM)
            {
                page.window->SetSize(m_rect.x + border_space,
                                     m_rect.y + border_space,
                                     width,
                                     height);
            }
            else //TODO: if (GetFlags() & wxAUI_NB_TOP)
            {
                page.window->SetSize(m_rect.x + border_space,
                                     m_rect.y + m_tabCtrlHeight,
                                     width,
                                     height);
            }
            // TODO: else if (GetFlags() & wxAUI_NB_LEFT){}
            // TODO: else if (GetFlags() & wxAUI_NB_RIGHT){}
        }
    }

protected:
    void DoGetSize(int* x, int* y) const
    {
        if (x)
            *x = m_rect.GetWidth();
        if (y)
            *y = m_rect.GetHeight();
    }

public:
    void Update()
    {
        // does nothing
    }

    wxRect m_rect;
    wxRect m_tab_rect;
    wxAuiTabCtrl* m_tabs;
    int m_tabCtrlHeight;
};
#endif // !wxCHECK_VERSION(3, 3, 0)

TabFreeAuiNotebook::TabFreeAuiNotebook(wxWindow *parent, wxWindowID id, const wxPoint &pos, const wxSize &size, long style)
        : wxAuiNotebook(parent, id, pos, size, style) { }

bool TabFreeAuiNotebook::AcceptsFocus() const { return false; }
bool TabFreeAuiNotebook::AcceptsFocusFromKeyboard() const { return false; }
bool TabFreeAuiNotebook::AcceptsFocusRecursively() const { return false; }

#if !wxCHECK_VERSION(3, 3, 0)
// SavePerspective and LoadPerspective below credit https://forums.kirix.com/viewtopicdafe.html?f=15&t=542
// with minor modifications to make it compile on modern wxWidgets.
wxString TabFreeAuiNotebook::SavePerspective() {
    // Build list of panes/tabs
    wxString tabs;
    wxAuiPaneInfoArray& all_panes = m_mgr.GetAllPanes();
     const size_t pane_count = all_panes.GetCount();

     for (size_t i = 0; i < pane_count; ++i)
     {
       wxAuiPaneInfo& pane = all_panes.Item(i);
       if (pane.name == wxT("dummy"))
             continue;

         wxTabFrameOurs* tabframe = (wxTabFrameOurs*)pane.window;

       if (!tabs.empty()) tabs += wxT("|");
       tabs += pane.name;
       tabs += wxT("=");
  
       // Add tabs, keyed by caption rather than position. Position (AddPage() call
       // order) isn't stable across app versions if a tab is ever added, removed, or
       // reordered, which would silently corrupt previously-saved layouts.
       size_t page_count = tabframe->m_tabs->GetPageCount();
       for (size_t p = 0; p < page_count; ++p)
       {
          wxAuiNotebookPage& page = tabframe->m_tabs->GetPage(p);
          const size_t page_idx = m_tabs.GetIdxFromWindow(page.window);

          if (p) tabs += wxT(",");

          if ((int)page_idx == m_curPage) tabs += wxT("*");
          else if ((int)p == tabframe->m_tabs->GetActivePage()) tabs += wxT("+");
          tabs += page.caption;
       }
    }
    tabs += wxT("@");

    // Add frame perspective
    tabs += m_mgr.SavePerspective();

    return tabs;
}

bool TabFreeAuiNotebook::LoadPerspective(const wxString& layout) {
    // Remove all tab ctrls (but still keep them in main index)
    const size_t tab_count = m_tabs.GetPageCount();
    std::set<wxString> readdedTabs;

    // Caption -> master index lookup, so saved entries resolve by tab identity
    // rather than by position (see SavePerspective()).
    std::map<wxString, size_t> captionToIdx;
    for (size_t i = 0; i < tab_count; ++i) {
        captionToIdx[m_tabs.GetPage(i).caption] = i;
    }

    for (size_t i = 0; i < tab_count; ++i) {
       wxWindow* wnd = m_tabs.GetWindowFromIdx(i);

       // find out which onscreen tab ctrl owns this tab
       wxAuiTabCtrl* ctrl;
       int ctrl_idx;
       if (!FindTab(wnd, &ctrl, &ctrl_idx))
          return false;

       // remove the tab from ctrl
       if (!ctrl->RemovePage(wnd))
          return false;
    }
    RemoveEmptyTabFrames();

    size_t sel_page = 0;

    // Creates a new (empty) tab group pane, docked at the bottom, named paneName.
    auto createTabGroup = [&](const wxString& paneName) -> wxAuiTabCtrl* {
        wxTabFrameOurs* new_tabs = new wxTabFrameOurs();
        new_tabs->m_tabs = new wxAuiTabCtrl(this, m_tabIdCounter++);
        new_tabs->m_tabs->SetArtProvider(m_tabs.GetArtProvider()->Clone());
        new_tabs->m_tabCtrlHeight = m_tabCtrlHeight;
        new_tabs->m_tabs->SetFlags(m_flags);

        wxAuiPaneInfo pane_info = wxAuiPaneInfo().Name(paneName).Bottom().CaptionVisible(false);
        m_mgr.AddPane(new_tabs, pane_info);

        return new_tabs->m_tabs;
    };

    wxString tabs = layout.BeforeFirst(wxT('@'));
    wxAuiTabCtrl *dest_tabs = nullptr; // last group known to hold >= 1 page
    bool anyEmptyGroupsCreated = false;
    while (1)
     {
       const wxString tab_part = tabs.BeforeFirst(wxT('|'));

       // if the string is empty, we're done parsing
         if (tab_part.empty())
             break;

       // Get pane name
       const wxString pane_name = tab_part.BeforeFirst(wxT('='));
       wxAuiTabCtrl* new_group = createTabGroup(pane_name);

       // Get list of tab id's and move them to pane
       wxString tab_list = tab_part.AfterFirst(wxT('='));
       ssize_t activePage = -1;
       while(1) {
          wxString tab = tab_list.BeforeFirst(wxT(','));
          if (tab.empty()) break;
          tab_list = tab_list.AfterFirst(wxT(','));

          // Check if this page has an 'active' marker
          const wxChar c = tab[0];
          if (c == wxT('+') || c == wxT('*')) {
             tab = tab.Mid(1);
          }

          auto captionIt = captionToIdx.find(tab);
          if (captionIt == captionToIdx.end()) continue; // tab no longer exists (e.g. removed in a newer version)
          const size_t tab_idx = captionIt->second;

          // Move tab to pane
          wxAuiNotebookPage& page = m_tabs.GetPage(tab_idx);
          const size_t newpage_idx = new_group->GetPageCount();
          new_group->InsertPage(page.window, page, newpage_idx);
          readdedTabs.insert(tab);

          if (c == wxT('+')) activePage = newpage_idx;
          else if ( c == wxT('*')) sel_page = tab_idx;
       }

       if (new_group->GetPageCount() == 0)
       {
           // None of this group's saved entries resolved to a current tab (e.g. an
           // old, pre-caption-keyed saved layout - see SavePerspective()). Leaving a
           // zero-page tab group behind confuses wxAuiNotebook's own drag-and-drop
           // handling (crashes with an assertion failure in GetPage() when the user
           // later drags a tab near it), so sweep it up below instead.
           anyEmptyGroupsCreated = true;
       }
       else
       {
           if (activePage >= 0) new_group->SetActivePage(activePage);
           new_group->DoShowHide();
           dest_tabs = new_group;
       }

       tabs = tabs.AfterFirst(wxT('|'));
    }

    if (anyEmptyGroupsCreated)
    {
        RemoveEmptyTabFrames();
    }

    // Load the frame perspective
    const wxString frames = layout.AfterFirst(wxT('@'));
    bool framesLoaded = m_mgr.LoadPerspective(frames);

    bool ok = true;
    if (dest_tabs == nullptr)
    {
        // Saved layout string parsed to zero tab groups (e.g. empty/corrupted). Rather
        // than crash on the dereference below, fall back to one default group holding
        // every tab, matching what a first-run/no-saved-layout state looks like.
        log_warn("Tab layout persistence: saved layout produced no tab groups; falling back to default layout.");
        dest_tabs = createTabGroup(wxT("default"));
        ok = false;
    }
    else if (!framesLoaded)
    {
        log_warn("Tab layout persistence: failed to restore frame perspective; layout may not match what was saved.");
        ok = false;
    }

    // Reinsert tabs that weren't persisted before
    for (size_t i = 0; i < tab_count; ++i) {
        wxAuiNotebookPage& page = m_tabs.GetPage(i);
        if (readdedTabs.find(page.caption) != readdedTabs.end())
        {
            continue;
        }
        const size_t newpage_idx = dest_tabs->GetPageCount();
        dest_tabs->InsertPage(page.window, page, newpage_idx);
    }

    // Force refresh of selection
    m_curPage = -1;
    SetSelection(sel_page);

    return ok;
}
#endif // !wxCHECK_VERSION(3, 3, 0)

//=========================================================================
// Code that lays out the main application window
//=========================================================================
namespace
{
wxPanel* CreateHorizonHeader(wxWindow* parent, int spacing)
{
    const auto& background = HorizonPalette::Banner;
    auto* header = new wxPanel(parent);
    header->SetBackgroundColour(background);
    auto* row = new wxBoxSizer(wxHORIZONTAL);

    const int markSize = 3 * spacing;
    auto* mark = new wxPanel(header, wxID_ANY, wxDefaultPosition, wxSize(markSize, markSize));
    mark->SetMinSize(wxSize(markSize, markSize));
    mark->SetBackgroundStyle(wxBG_STYLE_PAINT);
    mark->Bind(wxEVT_PAINT, [mark, background](wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(mark);
        dc.SetBackground(wxBrush(background));
        dc.Clear();

        std::unique_ptr<wxGraphicsContext> graphics(wxGraphicsContext::Create(dc));
        if (!graphics)
            return;

        const double scale = mark->GetClientSize().GetWidth() / 36.0;
        graphics->Scale(scale, scale);
        graphics->SetPen(wxPen(wxColour(57, 124, 121)));
        graphics->SetBrush(wxBrush(wxColour(23, 57, 72)));
        graphics->DrawRoundedRectangle(0.5, 0.5, 35, 35, 10);

        auto waveform = graphics->CreatePath();
        waveform.MoveToPoint(7.9, 18);
        waveform.AddLineToPoint(12.4, 18);
        waveform.AddLineToPoint(15.8, 12.4);
        waveform.AddLineToPoint(20.2, 23.6);
        waveform.AddLineToPoint(23.6, 15.8);
        waveform.AddLineToPoint(28.1, 15.8);
        auto accent = wxGraphicsPenInfo(wxColour(105, 226, 209), 1.8);
        accent.Cap(wxCAP_ROUND).Join(wxJOIN_ROUND);
        graphics->SetPen(graphics->CreatePen(accent));
        graphics->StrokePath(waveform);
    });
    row->Add(mark, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, spacing);

    auto* name = new wxStaticText(header, wxID_ANY, wxT("Horizon FREEDV " HORIZON_DISPLAY_VERSION));
    wxFont nameFont = name->GetFont();
    nameFont.SetPointSize(nameFont.GetPointSize() + 3);
    nameFont.SetWeight(wxFONTWEIGHT_BOLD);
    name->SetFont(nameFont);
    name->SetBackgroundColour(background);
    name->SetForegroundColour(HorizonPalette::Text);
    row->Add(name, 0, wxALIGN_CENTER_VERTICAL);

    auto* inset = new wxBoxSizer(wxVERTICAL);
    row->SetMinSize(wxSize(-1, markSize + 2 * spacing));
    inset->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT, spacing);
    header->SetSizer(inset);
    return header;
}
}

TopFrame::TopFrame(wxWindow* parent, wxWindowID id, const wxString& title, const wxPoint& pos, const wxSize& size, long style) : wxFrame(parent, id, title, pos, size, style)
{
    WXWIDGETS_SET_LAYOUT_DIRECTION;
#if wxUSE_POPUPWIN && wxUSE_TOOLTIPS
    new HorizonToolTips(this);
#endif
    
#if wxUSE_ACCESSIBILITY
    // Initialize accessibility logic
    SetAccessible(new NameOverrideAccessible([&]() {
        auto labelStr = GetLabel(); // note: should be equivalent to title.

        // Ensures NVDA reads back version numbers as "x point y ..." rather
        // than as a date.
        wxRegEx rePoint("\\.");
        // TRANSLATORS: Read aloud by screen readers in place of the "." in the version number.
        rePoint.ReplaceAll(&labelStr, _(" point "));
        
        return labelStr;
    }));
#endif // wxUSE_ACCESSIBILITY
    
    this->SetSizeHints(wxDefaultSize, wxDefaultSize);
    
    //=====================================================
    // Menubar Setup
    //=====================================================
    m_menubarMain = new wxMenuBar(wxMB_DOCKABLE);
    file = new wxMenu();

#if !defined(__WXGTK__)
    /* "On Top" isn't reliable on Linux, so there's no point in having it visible. */
    wxMenuItem* m_menuItemOnTop;
    m_menuItemOnTop = new wxMenuItem(file, wxID_ANY, wxString(_("Keep &On Top")) , _("Always keeps FreeDV above other windows"), wxITEM_CHECK);
    file->Append(m_menuItemOnTop);
    this->Connect(m_menuItemOnTop->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnTop));
#endif // !defined(__WXGTK__)

    wxMenuItem* m_menuItemExit;
    m_menuItemExit = new wxMenuItem(file, wxID_EXIT, wxString(_("E&xit")) , _("Exit Program"), wxITEM_NORMAL);
    file->Append(m_menuItemExit);

    m_menubarMain->Append(file, _("&File"));

    settings = new wxMenu();

    // wxID_PREFERENCES causes wxWidgets to move this item into the application
    // menu on macOS automatically. On other platforms it stays in Settings.
    wxMenuItem* m_menuItemOptions;
#ifdef __WXMAC__
    m_menuItemOptions = new wxMenuItem(settings, wxID_PREFERENCES, wxString(_("&Edit Settings...\tCTRL-,")) , _("Miscellaneous FreeDV configuration options"), wxITEM_NORMAL);
#else
    m_menuItemOptions = new wxMenuItem(settings, wxID_PREFERENCES, wxString(_("&Edit Settings...")) , _("Miscellaneous FreeDV configuration options"), wxITEM_NORMAL);
#endif // __WXMAC__
    settings->Append(m_menuItemOptions);
#ifdef __WXMSW__
    auto* languages = new wxMenu();
    const auto selectedLanguage = HorizonAssets::Language();
    for (const auto& language : {wxString("en"), wxString("ja")})
    {
        auto* choice = languages->AppendRadioItem(wxID_ANY,
            language == "ja" ? wxS("\u65E5\u672C\u8A9E") : wxS("English"));
        choice->Check(language == selectedLanguage);
        Bind(wxEVT_MENU, [this, language](wxCommandEvent&) {
            if (language == HorizonAssets::Language()) return;
            if (HorizonAssets::SetLanguage(language))
                wxMessageBox(_("Restart Horizon FREEDV to apply the language."), _("Language"),
                    wxOK | wxICON_INFORMATION, this);
            else
                wxMessageBox(_("Horizon FREEDV could not save the language in its installation folder."),
                    _("Language"), wxOK | wxICON_ERROR, this);
        }, choice->GetId());
    }
    settings->AppendSubMenu(languages, _("Language"));
#endif
    auto qrzSettings = settings->Append(wxID_ANY, _("QRZ Account..."));
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_qrzPanel->ShowAccountSettings(); }, qrzSettings->GetId());

    wxMenuItem* m_menuItemSetupWizard;
    m_menuItemSetupWizard = new wxMenuItem(settings, wxID_ANY, wxString(_("Setup &Wizard...")), _("Re-run the FreeDV Setup Wizard"), wxITEM_NORMAL);
    settings->Append(m_menuItemSetupWizard);

    settings->AppendSeparator();

    m_menuItemExportConfig = new wxMenuItem(settings, wxID_ANY, wxString(_("&Export Configuration...")) , _("Exports the current FreeDV configuration to a file"), wxITEM_NORMAL);
    settings->Append(m_menuItemExportConfig);

    m_menuItemImportConfig = new wxMenuItem(settings, wxID_ANY, wxString(_("&Use Configuration...")) , _("Loads a FreeDV configuration from a file"), wxITEM_NORMAL);
    settings->Append(m_menuItemImportConfig);

    wxMenuItem* m_menuItemLoadDefaultConfig;
    m_menuItemLoadDefaultConfig = new wxMenuItem(settings, wxID_ANY, wxString(_("Load &Default Configuration")) , _("Resets FreeDV to its default configuration"), wxITEM_NORMAL);
    settings->Append(m_menuItemLoadDefaultConfig);

    m_menubarMain->Append(settings, _("&Settings"));

    tools = new wxMenu();

    wxMenuItem* m_menuItemFilter;
    m_menuItemFilter = new wxMenuItem(tools, wxID_ANY, wxString(_("Filter &Audio...")) , _("Configures audio filtering"), wxITEM_NORMAL);
    tools->Append(m_menuItemFilter);

    tools->AppendSeparator();

    m_menuItemPlayFileFromRadio = new wxMenuItem(tools, wxID_ANY, wxString(_("Start &Play File - From Radio...")) , _("Pipes radio sound input from file"), wxITEM_NORMAL);
    g_playFileFromRadioEventId = m_menuItemPlayFileFromRadio->GetId();
    tools->Append(m_menuItemPlayFileFromRadio);

    auto* callingFrequencies = tools->Append(wxID_ANY, _("Calling frequencies..."));
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        wxDialog dialog(this, wxID_ANY, _("FreeDV calling frequencies"),
            wxDefaultPosition, FromDIP(wxSize(470, 530)), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
        auto* layout = new wxBoxSizer(wxVERTICAL);
        auto* table = new wxListCtrl(&dialog, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            wxLC_REPORT | wxLC_SINGLE_SEL);
        table->InsertColumn(0, _("Band"), wxLIST_FORMAT_LEFT, FromDIP(158));
        table->InsertColumn(1, _("Frequency (MHz)"), wxLIST_FORMAT_RIGHT, FromDIP(137));
        table->InsertColumn(2, _("Mode"), wxLIST_FORMAT_LEFT, FromDIP(72));
        table->InsertColumn(3, _("Fav"), wxLIST_FORMAT_CENTER, FromDIP(46));
        const bool radeV2 = std::strcmp(wxGetApp().frame->SelectedModemMode(), "RADEV2") == 0;
        for (const auto& entry : HorizonPreferences::Frequencies)
        {
            const auto frequency = entry.Frequency(radeV2);
            const auto row = table->InsertItem(table->GetItemCount(), wxString::FromAscii(entry.band));
            table->SetItem(row, 1, wxString::FromAscii(frequency));
            table->SetItem(row, 2, wxString::FromAscii(entry.Sideband(UsesUpperSidebandOnEveryBand(wxGetApp().frame->SelectedModemMode()))));
            if (HorizonPreferences::Favorite(frequency))
                table->SetItem(row, 3, wxS("\u2605"));
            if (wxString::FromAscii(frequency) == "14.236")
            {
                table->SetItemFont(row, table->GetFont().Bold());
                table->SetItem(row, 0, _("20 m (most common)"));
            }
        }
        auto* favorite = new wxButton(&dialog, wxID_ANY, _("Toggle favorite"));
        auto toggle = [table, radeV2](wxEvent&) {
            const auto row = table->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
            if (row < 0) return;
            const auto frequency = HorizonPreferences::Frequencies[row].Frequency(radeV2);
            const bool add = !HorizonPreferences::Favorite(frequency);
            HorizonPreferences::SetFavorite(frequency, add);
            table->SetItem(row, 3, add ? wxString(wxS("\u2605")) : wxString());
            wxGetApp().frame->RefreshFrequencyChoices();
        };
        favorite->Bind(wxEVT_BUTTON, toggle);
        table->Bind(wxEVT_LIST_ITEM_ACTIVATED, toggle);
        layout->Add(table, 1, wxEXPAND | wxALL, FromDIP(10));
        layout->Add(favorite, 0, wxLEFT | wxBOTTOM, FromDIP(10));
        layout->Add(dialog.CreateStdDialogButtonSizer(wxOK), 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
        dialog.SetSizer(layout);
        dialog.CentreOnParent();
        dialog.ShowModal();
    }, callingFrequencies->GetId());
#ifdef __WXMSW__
    auto* link = tools->AppendCheckItem(wxID_ANY, _("Connect automatically to Horizon LOG"));
    if (auto* config = wxConfigBase::Get(false))
        link->Check(config->ReadBool("/Horizon/LinkHorizonLog", wxGetApp().customConfigFileName.empty()));
    Bind(wxEVT_MENU, [](wxCommandEvent& event) {
        HorizonPreferences::Set("LinkHorizonLog", event.IsChecked());
        wxGetApp().frame->RefreshHorizonLogConnection();
    }, link->GetId());
    auto* verifyLink = tools->Append(wxID_ANY, _("Check Horizon LOG link..."));
    Bind(wxEVT_MENU, [](wxCommandEvent&) { wxGetApp().frame->ShowHorizonLogStatus(); }, verifyLink->GetId());
#endif
    auto* profiles = tools->Append(wxID_ANY, _("Station profiles..."));
    Bind(wxEVT_MENU, [](wxCommandEvent&) { wxGetApp().frame->ManageAudioProfiles(); }, profiles->GetId());
    auto* catReadback = tools->Append(wxID_ANY, _("CAT readback"));
    Bind(wxEVT_MENU, [](wxCommandEvent&) { wxGetApp().frame->ShowCatReadback(); }, catReadback->GetId());
    auto* heard = tools->Append(wxID_ANY, _("Stations heard..."));
    Bind(wxEVT_MENU, [](wxCommandEvent&) { wxGetApp().frame->ShowStationsHeard(); }, heard->GetId());
    auto* diagnostic = tools->Append(wxID_ANY, _("Copy radio diagnostic"));
    Bind(wxEVT_MENU, [](wxCommandEvent&) { wxGetApp().frame->CopyRadioDiagnostic(); }, diagnostic->GetId());
    tools->AppendSeparator();
    auto* checkForUpdates = tools->Append(wxID_ANY, _("Check for updates…"));
    Bind(wxEVT_MENU, [](wxCommandEvent&) { wxGetApp().frame->CheckForHorizonUpdates(true); }, checkForUpdates->GetId());
#if wxUSE_WEBREQUEST
    auto* startupUpdates = tools->AppendCheckItem(wxID_ANY, _("Check for updates at startup"));
    if (auto* config = wxConfigBase::Get(false))
        startupUpdates->Check(config->ReadBool("/Horizon/CheckUpdatesAtStartup", wxGetApp().customConfigFileName.empty()));
    Bind(wxEVT_MENU, [](wxCommandEvent& event) {
        HorizonPreferences::Set("CheckUpdatesAtStartup", event.IsChecked());
    }, startupUpdates->GetId());
#endif
    for (const auto& key : {wxString("Compact"), wxString("High contrast")})
    {
        auto* item = tools->AppendCheckItem(wxID_ANY, key);
        item->Check(HorizonPreferences::Enabled(key));
        Bind(wxEVT_MENU, [this, key](wxCommandEvent& event) {
            HorizonPreferences::Set(key, event.IsChecked());
            wxMessageBox(_("This display preference applies the next time Horizon FREEDV opens."),
                _("Display"), wxOK | wxICON_INFORMATION, this);
        }, item->GetId());
    }
    m_menubarMain->Append(tools, _("&Tools"));

    help = new wxMenu();
    help->Append(wxID_ABOUT, _("About Horizon FREEDV"));
    m_menubarMain->Append(help, _("&About"));

    this->SetMenuBar(m_menubarMain);
#ifdef __WXMSW__
    ::SetMenu(static_cast<HWND>(GetHandle()), nullptr);
    ::DrawMenuBar(static_cast<HWND>(GetHandle()));
#endif

    HorizonPalette::ApplyContrast(HorizonPreferences::Enabled("High contrast"));
    auto* shell = new wxPanel(this);
    m_workspaceSplitter = new wxSplitterWindow(shell, wxID_ANY, wxDefaultPosition,
        wxDefaultSize, wxSP_3D | wxSP_LIVE_UPDATE);
    m_workspaceSplitter->SetMinimumPaneSize(1);
    m_workspaceSplitter->SetSashGravity(0.5);
    m_panel = new wxPanel(m_workspaceSplitter);

#if wxCHECK_VERSION(3,1,0)
    const int spacing = FromDIP(12);
#else
    const int spacing = 12;
#endif
    auto* shellSizer = new wxBoxSizer(wxVERTICAL);
    auto banner = CreateHorizonHeader(shell, spacing);
    auto* headerRow = banner->GetSizer()->GetItem(size_t(0))->GetSizer();
    if ((m_bannerMenus = CreateHeaderMenus(banner)))
        headerRow->Add(m_bannerMenus, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, spacing);
    headerRow->Add(CreatePropagationStrip(banner), 1, wxEXPAND | wxLEFT, spacing);
    auto addReadout = [this, banner, headerRow](const wxString& name,
        const wxString& label, const wxColour& colour, bool large) {
        const bool badge = name == "main.radioState";
        auto* parent = badge ? new wxPanel(banner) : banner;
        auto* readout = new wxStaticText(parent, wxID_ANY, label, wxDefaultPosition, wxDefaultSize,
            badge ? wxALIGN_CENTER : wxALIGN_LEFT);
        readout->SetName(name);
        readout->SetBackgroundColour(HorizonPalette::Banner);
        readout->SetForegroundColour(colour);
        auto font = readout->GetFont().Bold();
        if (large) font.SetPointSize(font.GetPointSize() + 9);
        readout->SetFont(font);
        if (badge)
        {
            auto* badgeLayout = new wxBoxSizer(wxVERTICAL);
            badgeLayout->AddStretchSpacer();
            badgeLayout->Add(readout, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(5));
            badgeLayout->AddStretchSpacer();
            parent->SetSizer(badgeLayout);
            parent->SetMinSize(FromDIP(wxSize(96, 30)));
            parent->SetBackgroundColour(HorizonPalette::Well);
        }
        headerRow->Add(badge ? static_cast<wxWindow*>(parent) : readout,
            0, wxALIGN_CENTER_VERTICAL | wxLEFT,
            FromDIP(name == "main.radioMode" || name == "main.radioFrequency" ? 14 :
                name == "main.radioModem" ? 5 : 10));
        return readout;
    };
    m_bannerCallsign = addReadout("main.radioReceivedCallsign", wxEmptyString, HorizonPalette::Waiting, true);
    m_bannerCallsign->SetToolTip(_("Last callsign decoded from the radio signal."));
    m_bannerCallsign->Hide();
    m_bannerFrequency = addReadout("main.radioFrequency", _("Frequency unknown"), HorizonPalette::Waiting, true);
    m_bannerRadio = addReadout("main.radioMode", wxEmptyString, HorizonPalette::Waiting, true);
    m_bannerPassband = addReadout("main.radioPassband", _("CAT unavailable"), HorizonPalette::Muted, false);
    m_bannerModem = addReadout("main.radioModem", "RADEV1", HorizonPalette::Selected, false);
    m_bannerState = addReadout("main.radioState", _("Stopped"), HorizonPalette::Muted, false);
    m_bannerState->SetBackgroundColour(HorizonPalette::Well);
    m_passageClock = addReadout("main.passageClock", "", HorizonPalette::Muted, false);
    m_passageClock->SetToolTip(_("Time in this passage / remaining TX time."));
    m_passageClock->SetMinSize(FromDIP(wxSize(86, -1)));
    auto* utc = addReadout("main.utcClock", wxDateTime::UNow().Format("%H:%M", wxDateTime::UTC),
        HorizonPalette::Waiting, true);
    utc->SetMinSize(wxSize(utc->GetTextExtent("88:88").x + FromDIP(3), -1));
    auto* utcSuffix = addReadout("main.utcSuffix", "UTC", HorizonPalette::Waiting, true);
    utcSuffix->SetMinSize(wxSize(utcSuffix->GetTextExtent("UTC").x + FromDIP(4), -1));
    utc->Bind(wxEVT_UPDATE_UI, [utc](wxUpdateUIEvent&) {
        const auto label = wxDateTime::UNow().Format("%H:%M", wxDateTime::UTC);
        if (utc->GetLabel() != label)
            utc->SetLabel(label);
    });
    auto* donate = new wxButton(banner, wxID_ANY, "PayPal", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    donate->SetName("main.paypalDonation");
    donate->SetToolTip(_("Donate with PayPal"));
    const auto payPalImagePath = HorizonAssets::InstalledFile("horizon-paypal.png");
    if (wxFileExists(payPalImagePath))
    {
        const wxImage qr(payPalImagePath, wxBITMAP_TYPE_PNG);
        if (qr.IsOk())
        {
            const auto size = FromDIP(40);
            donate->SetBitmap(wxBitmap(qr.Scale(size, size, wxIMAGE_QUALITY_HIGH)));
            donate->SetBitmapMargins(FromDIP(3), FromDIP(2));
        }
    }
    donate->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ShowPayPalDonation(); });
    headerRow->Add(donate, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));

    shellSizer->Add(banner, 0, wxEXPAND);
    shellSizer->Add(m_workspaceSplitter, 1, wxEXPAND);
    shell->SetSizer(shellSizer);
    auto* dashboard = new wxBoxSizer(wxVERTICAL);
    auto* workspace = new wxBoxSizer(wxHORIZONTAL);

    //=====================================================
    // Left side
    //=====================================================
    wxSizer* leftOuterSizer = new wxBoxSizer(wxVERTICAL);
    auto* leftSizer = new wxBoxSizer(wxVERTICAL);

    auto* snrBox = new RadioSection(m_panel, _("SNR"), wxVERTICAL);
    auto* snrSizer = snrBox->Content();
    auto* snrViews = new wxSimplebook(snrBox, wxID_ANY);
    auto* classicSnr = new wxPanel(snrViews);
    auto* classicSizer = new wxBoxSizer(wxVERTICAL);
    classicSnr->SetSizer(classicSizer);

    //------------------------------
    // S/N ratio Gauge (vert. bargraph)
    //------------------------------
    m_gaugeSNR = new HorizonSnrGauge(classicSnr);
    m_gaugeSNR->SetToolTip(_("SNR in dB appears after the modem locks onto a received FreeDV signal. In No sync, use Level and Waterfall to check radio audio."));
    classicSizer->Add(m_gaugeSNR, 1, wxALIGN_CENTER_HORIZONTAL|static_cast<int>(wxALL), 10);

    //------------------------------
    // Box for S/N ratio (Numeric)
    //------------------------------
    m_textSNR = new wxStaticText(classicSnr, wxID_ANY, wxT("--"), wxDefaultPosition, wxDefaultSize,
        wxALIGN_CENTRE | wxST_NO_AUTORESIZE);
    wxFont snrFont = m_textSNR->GetFont();
    snrFont.SetPointSize(snrFont.GetPointSize() + 4);
    snrFont.SetWeight(wxFONTWEIGHT_BOLD);
    m_textSNR->SetFont(snrFont);
    m_textSNR->SetForegroundColour(HorizonPalette::PttAmber);
    m_textSNR->SetMinSize(FromDIP(wxSize(132, -1)));
    m_textSNR->SetToolTip(m_gaugeSNR->GetToolTipText());
    classicSizer->Add(m_textSNR, 0, wxALIGN_CENTER_HORIZONTAL, 1);
    m_alternativeSNR = new SnrAlternative(snrViews);
    snrViews->AddPage(classicSnr, _("Classic"));
    snrViews->AddPage(m_alternativeSNR, _("Alternative"));
    snrViews->SetMinSize(classicSizer->GetMinSize());
    snrSizer->Add(snrViews, 1, wxEXPAND);
    auto* heading = snrBox->Heading();
    heading->SetLabelText(wxS("SNR  \u25BE"));
    heading->SetCursor(wxCursor(wxCURSOR_HAND));
    const wxString modes[] = {_("Classic"), _("Large number"), _("30-second graph")};
    auto current = std::make_shared<int>(0);
    auto chooseSnr = [this, snrViews, heading, current, modes](int mode) {
        mode = std::clamp(mode, 0, 2);
        *current = mode;
        m_alternativeSNR->SelectGraph(mode == 2);
        snrViews->ChangeSelection(mode > 0 ? 1 : 0);
        heading->SetToolTip(_("SNR display") + "  |  " + modes[mode]);
    };
    chooseSnr(wxConfigBase::Get()->ReadLong("/Horizon/SnrDisplay", 0));
    auto snrMenu = [heading, current, modes, chooseSnr](wxMouseEvent&) {
        wxMenu menu;
        for (int i = 0; i < 3; ++i)
        {
            auto* item = menu.AppendRadioItem(wxID_ANY, modes[i]);
            if (i == *current) item->Check();
            menu.Bind(wxEVT_MENU, [i, chooseSnr](wxCommandEvent&) {
                chooseSnr(i);
                auto* config = wxConfigBase::Get();
                config->Write("/Horizon/SnrDisplay", long(i));
                config->Flush();
            }, item->GetId());
        }
        heading->PopupMenu(&menu, wxPoint(0, heading->GetSize().y));
    };
    heading->Bind(wxEVT_LEFT_UP, snrMenu);
    heading->Bind(wxEVT_RIGHT_UP, snrMenu);

    //------------------------------
    // S/N ratio slow Checkbox
    //------------------------------
    m_ckboxSNR = new wxCheckBox(snrBox, wxID_ANY, _("Slow"), wxDefaultPosition, wxDefaultSize, wxCHK_2STATE);
    m_ckboxSNR->SetForegroundColour(HorizonPalette::Text);
    m_ckboxSNR->SetToolTip(_("Smooth but slow SNR estimation"));
    snrSizer->Add(m_ckboxSNR, 0, wxALIGN_CENTER_HORIZONTAL, 5);

    leftSizer->Add(snrBox, 0, static_cast<int>(wxEXPAND)|static_cast<int>(wxALL), 2);

    //------------------------------
    // Signal Level(vert. bargraph)
    //------------------------------
    auto* levelBox = new RadioSection(m_panel, _("Level"), wxVERTICAL);
    auto* levelSizer = levelBox->Content();

    // LED-style meter, 13x12px segments (see LEVEL_METER_* in defines.h).
    m_gaugeLevel = new LevelMeterLed(
        levelBox, wxID_ANY, -LEVEL_GAUGE_MIN_DB, 0.0f, LEVEL_METER_SEGMENT_DB,
        LEVEL_METER_AMBER_START_DBFS, LEVEL_METER_RED_START_DBFS, 13, 12);
    m_gaugeLevel->SetToolTip(_("RX: Peak level of radio audio. TX: Peak level after Mic Gain, before noise reduction and automatic gain control."));
    levelSizer->Add(m_gaugeLevel, 0, static_cast<int>(wxALIGN_CENTER_HORIZONTAL)|static_cast<int>(wxALL), 10);
    
    leftSizer->Add(levelBox ,0, static_cast<int>(wxALL)|static_cast<int>(wxEXPAND), 2);

    auto* micGainBox = new RadioSection(m_panel, _("Mic Gain"), wxHORIZONTAL);
    auto* micGainSizer = micGainBox->Content();
    m_sliderMicInputGain = new wxSlider(micGainBox, wxID_ANY, 0, -20, 20);
    m_sliderMicInputGain->SetMinSize(FromDIP(wxSize(76, -1)));
    m_sliderMicInputGain->SetToolTip(_("Adjusts live microphone gain before audio processing."));
    m_textMicInputGain = new wxStaticText(micGainBox, wxID_ANY, "0 dB",
        wxDefaultPosition, FromDIP(wxSize(56, -1)), wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
    m_textMicInputGain->SetFont(m_textMicInputGain->GetFont().Bold());
    m_textMicInputGain->SetForegroundColour(HorizonPalette::Text);
    micGainSizer->Add(m_sliderMicInputGain, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(4));
    micGainSizer->Add(m_textMicInputGain, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    leftSizer->Add(micGainBox, 0, wxEXPAND | wxALL, 2);

    auto* alcBox = new RadioSection(m_panel, _("Adjust ALC"), wxHORIZONTAL);
    auto* alcSizer = alcBox->Content();
    m_sliderTxDrive = new wxSlider(alcBox, wxID_ANY, TX_ATTENUATION_DEFAULT,
        TX_ATTENUATION_MIN, TX_ATTENUATION_MAX);
    m_sliderTxDrive->SetPageSize(TX_ATTENUATION_LARGE_STEP);
    m_sliderTxDrive->SetMinSize(FromDIP(wxSize(76, -1)));
    m_sliderTxDrive->SetToolTip(_("Adjusts audio sent to the radio. Watch the radio's ALC meter during FreeDV transmission and raise the level until it barely moves."));
    alcBox->SetToolTip(m_sliderTxDrive->GetToolTipText());
    m_textAlcDrive = new wxStaticText(alcBox, wxID_ANY, "0.0 dB",
        wxDefaultPosition, FromDIP(wxSize(56, -1)), wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
    alcSizer->Add(m_sliderTxDrive, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(4));
    alcSizer->Add(m_textAlcDrive, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    m_textAlcDrive->SetForegroundColour(HorizonPalette::Waiting);
    m_textAlcDrive->SetFont(m_textAlcDrive->GetFont().Bold());
    leftSizer->Add(alcBox, 0, wxEXPAND | wxALL, 2);


    //------------------------------
    // Sync  Indicator box
    //------------------------------
    auto* syncBox = new RadioSection(m_panel, _("Sync"), wxVERTICAL);
    auto* sbSizer3_33 = syncBox->Content();

    m_textSync = new wxStaticText(syncBox, wxID_ANY, _("Stopped"), wxDefaultPosition, wxDefaultSize, wxALIGN_CENTRE);
    m_textSync->SetFont(m_textSync->GetFont().Bold());
    m_textSync->SetForegroundColour(HorizonPalette::Muted);
    sbSizer3_33->Add(m_textSync, 0, wxALIGN_CENTER_HORIZONTAL, 1);

    m_textCurrentDecodeMode = new wxStaticText(syncBox, wxID_ANY, wxString::Format(_("Mode: %s"), _("unk")), wxDefaultPosition, wxDefaultSize, wxALIGN_CENTRE);
    m_textCurrentDecodeMode->SetForegroundColour(HorizonPalette::Muted);
    sbSizer3_33->Add(m_textCurrentDecodeMode, 0, wxALIGN_CENTER_HORIZONTAL, 1);
    
    m_btnCenterRx = new wxButton(syncBox, wxID_ANY, _("C&enter RX"), wxDefaultPosition, wxDefaultSize, 0);
    sbSizer3_33->Add(m_btnCenterRx, 0, static_cast<int>(wxALL) | wxALIGN_CENTRE, 5);
    
    syncBox->SetMinSize(syncBox->GetSizer()->CalcMin());
    leftSizer->Add(syncBox, 0, wxALL | wxEXPAND, 2);

    //------------------------------
    // Audio Recording/Playback
    //------------------------------
    auto* audioBox = new RadioSection(m_panel, _("Audio Recording"), wxVERTICAL);
    auto* sbSizerAudioRecordPlay = audioBox->Content();
    
    m_audioRecord = new wxToggleButton(audioBox, wxID_ANY, _("Record"), wxDefaultPosition, wxDefaultSize, 0);
    m_audioRecord->SetToolTip(_("Records incoming over the air signals as well as anything transmitted."));
    sbSizerAudioRecordPlay->Add(m_audioRecord, 0, static_cast<int>(wxALL) | wxALIGN_CENTER_HORIZONTAL, 5);
   
    leftSizer->Add(audioBox, 0, static_cast<int>(wxALL)|static_cast<int>(wxEXPAND), 2);

    //------------------------------
    // QSO logging
    //------------------------------
    auto* logBox = new RadioSection(m_panel, _("Logging"), wxVERTICAL);
    auto* sbSizerLogging = logBox->Content();
    
    m_logQSO = new wxButton(logBox, wxID_ANY, _("Log QSO"), wxDefaultPosition, wxDefaultSize, 0);
    m_logQSO->SetFont(m_logQSO->GetFont().Bold());
    m_logQSO->SetToolTip(_("Logs most recent QSO."));
    m_logQSO->Disable();
    sbSizerLogging->Add(m_logQSO, 0, static_cast<int>(wxALL) | wxALIGN_CENTER_HORIZONTAL, 5);
    
    m_publicReporting = new wxButton(logBox, wxID_ANY, _("Reporting OFF"));
    m_publicReporting->SetName("main.publicReporting");
    m_publicReporting->SetToolTip(_("Pause or resume FreeDV Reporter and PSK Reporter without stopping the modem."));
    sbSizerLogging->Add(m_publicReporting, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(5));

    leftSizer->Add(logBox, 0, static_cast<int>(wxALL)|static_cast<int>(wxEXPAND), 2);



    //------------------------------
    // BER Frames box
    //------------------------------

    statsPane = new wxScrolledWindow(m_panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL);
    statsPane->SetName("main.decodeStats");
    statsPane->SetScrollRate(0, FromDIP(12));
    statsBox = new RadioSection(statsPane, _("Stats"), wxVERTICAL);
    auto* sbSizer_ber = statsBox->Content();

    m_BtnBerReset = new wxButton(statsBox, wxID_ANY, _("&Reset"), wxDefaultPosition, wxDefaultSize, 0);
    sbSizer_ber->Add(m_BtnBerReset, 0, wxALIGN_CENTER_HORIZONTAL|wxALIGN_CENTER_VERTICAL|static_cast<int>(wxALL), 5);

    m_textBits = new wxStaticText(statsBox, wxID_ANY, wxString::Format(_("Bits: %d"), 0), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    sbSizer_ber->Add(m_textBits, 0, static_cast<int>(wxALL) | wxALIGN_LEFT, 1);
    m_textErrors = new wxStaticText(statsBox, wxID_ANY, wxString::Format(_("Errs: %d"), 0), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    sbSizer_ber->Add(m_textErrors, 0, static_cast<int>(wxALL) | wxALIGN_LEFT, 1);
    m_textBER = new wxStaticText(statsBox, wxID_ANY, wxString::Format(_("BER: %4.3f"), 0.0), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    sbSizer_ber->Add(m_textBER, 0, static_cast<int>(wxALL) | wxALIGN_LEFT, 1);
    m_textResyncs = new wxStaticText(statsBox, wxID_ANY, wxString::Format(_("Resyncs: %d"), 0), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    sbSizer_ber->Add(m_textResyncs, 0, static_cast<int>(wxALL) | wxALIGN_LEFT, 1);
    m_textClockOffset = new wxStaticText(statsBox, wxID_ANY, wxString::Format(_("ClkOff: %+-d"), 0), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    m_textClockOffset->SetMinSize(wxSize(125,-1));
    sbSizer_ber->Add(m_textClockOffset, 0, static_cast<int>(wxALL) | wxALIGN_LEFT, 1);
    m_textFreqOffset = new wxStaticText(statsBox, wxID_ANY, wxString::Format(_("FrqOff: %3.1f"), 0.0), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    sbSizer_ber->Add(m_textFreqOffset, 0, static_cast<int>(wxALL) | wxALIGN_LEFT, 1);
    m_textSyncMetric = new wxStaticText(statsBox, wxID_ANY, wxString::Format(_("Sync: %3.2f"), 0.0), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    sbSizer_ber->Add(m_textSyncMetric, 0, static_cast<int>(wxALL) | wxALIGN_LEFT, 1);
    m_textCodec2Var = new wxStaticText(statsBox, wxID_ANY, wxString::Format(_("Var: %4.1f"), 0.0), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    sbSizer_ber->Add(m_textCodec2Var, 0, static_cast<int>(wxALL) | wxALIGN_LEFT, 1);

    statsBox->SetMinSize(statsBox->GetSizer()->CalcMin());
    auto* statsSizer = new wxBoxSizer(wxVERTICAL);
    statsSizer->Add(statsBox, 0, wxEXPAND);
    statsPane->SetSizer(statsSizer);
    statsPane->SetMinSize(wxSize(-1, 0));
    statsPane->SetMaxSize(wxSize(-1, statsSizer->GetMinSize().y));

    leftOuterSizer->Add(leftSizer, 0, wxALL | wxEXPAND, 1);
    leftOuterSizer->Add(statsPane, 1, wxEXPAND | wxLEFT | wxRIGHT, 3);
    workspace->Add(leftOuterSizer, 0, wxEXPAND | wxRIGHT, spacing);

    //=====================================================
    // Center Section
    //=====================================================
    wxBoxSizer* centerSizer = new wxBoxSizer(wxVERTICAL);
    wxBoxSizer* upperSizer = new wxBoxSizer(wxVERTICAL);

    //=====================================================
    // Tabbed Notebook control containing display graphs
    //=====================================================

    long nb_style = wxAUI_NB_TOP | wxAUI_NB_TAB_SPLIT | wxAUI_NB_TAB_MOVE | wxAUI_NB_SCROLL_BUTTONS;
    m_auiNbookCtrl = new TabFreeAuiNotebook(m_panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, nb_style);
    // This line sets the fontsize for the tabs on the notebook control
    m_auiNbookCtrl->SetMinSize(wxSize(375,375));

    upperSizer->Add(m_auiNbookCtrl, 1, wxALIGN_TOP|static_cast<int>(wxEXPAND), 1);
    centerSizer->Add(upperSizer, 1, wxALIGN_TOP|static_cast<int>(wxEXPAND), 0);

    // lower middle used for user ID

    wxBoxSizer* lowerSizer;
    lowerSizer = new wxBoxSizer(wxHORIZONTAL);

    // Shared with the radio callbacks that supply the header readout.
    m_txtModeStatus = new wxStaticText(m_panel, wxID_ANY, _("unk"));
    m_txtModeStatus->Disable();
    m_txtModeStatus->Hide();

    m_BtnCallSignReset = new wxButton(m_panel, wxID_ANY, _("&Clear"), wxDefaultPosition, wxDefaultSize, 0);
    m_BtnCallSignReset->Hide();

    m_txtCtrlCallSign = new wxTextCtrl(m_panel, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_READONLY);
    m_txtCtrlCallSign->SetToolTip(_("Call Sign of transmitting station will appear here"));
    m_txtCtrlCallSign->SetSizeHints(wxSize(100,-1));

    m_cboLastReportedCallsigns = new wxComboCtrl(m_panel, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxCB_READONLY);
    m_lastReportedCallsignListView = new wxListViewComboPopup(m_BtnCallSignReset);
    m_cboLastReportedCallsigns->SetPopupControl(m_lastReportedCallsignListView);
    m_cboLastReportedCallsigns->SetSizeHints(wxSize(400,-1));
    m_cboLastReportedCallsigns->SetPopupMaxHeight(150);
    
    m_lastReportedCallsignListView->InsertColumn(0, _("Callsign"), wxLIST_FORMAT_LEFT, 100);
    m_lastReportedCallsignListView->InsertColumn(1, _("Frequency"), wxLIST_FORMAT_RIGHT, 75);
    m_lastReportedCallsignListView->InsertColumn(2, _("Date/Time"), wxLIST_FORMAT_LEFT, 175);
    m_lastReportedCallsignListView->InsertColumn(3, _("SNR"), wxLIST_FORMAT_RIGHT, 50);

    m_txtCtrlCallSign->Hide();
    m_cboLastReportedCallsigns->Hide();
    lowerSizer->Add(1, FromDIP(26));
    lowerSizer->SetMinSize(wxSize(375,-1));
    auto* receptionRow = new wxBoxSizer(wxHORIZONTAL);
    m_rxReception = new wxStaticText(m_panel, wxID_ANY, _("Modem stopped"), wxDefaultPosition,
        wxDefaultSize, wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    m_rxReception->SetForegroundColour(HorizonPalette::Muted);
    receptionRow->Add(m_rxReception, 1, wxALIGN_CENTER_VERTICAL);
    m_waterfallContrast = new wxSlider(m_panel, wxID_ANY, 20, 10, 40, wxDefaultPosition, FromDIP(wxSize(75, -1)));
    m_waterfallContrast->SetToolTip(_("Waterfall contrast range in dB."));
    receptionRow->Add(m_waterfallContrast, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    m_plotLayoutButton = new wxButton(m_panel, wxID_ANY, _("Plots"), wxDefaultPosition,
        wxDefaultSize, wxBU_EXACTFIT);
    m_plotLayoutButton->SetName("main.plotLayout");
    m_plotLayoutButton->SetToolTip(_("Show one plot or split the plot area into two views."));
    receptionRow->Add(m_plotLayoutButton, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    centerSizer->Add(receptionRow, 0, wxEXPAND | wxTOP, FromDIP(2));
    centerSizer->Add(lowerSizer, 0, static_cast<int>(wxEXPAND), 2);
    centerSizer->SetMinSize(wxSize(375,375));
    workspace->Add(centerSizer, 1, wxEXPAND);
    
    //=====================================================
    // Right side
    //=====================================================
    auto* radioPane = new wxScrolledWindow(m_panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL);
    radioPane->SetName("main.radioControls");
    radioPane->SetMinSize(FromDIP(wxSize(195, -1)));
    radioPane->SetScrollRate(0, FromDIP(12));
    rightSizer = new wxBoxSizer(wxVERTICAL);
    radioPane->SetSizer(rightSizer);
    const int sectionGap = FromDIP(1);

    // Transmit Level slider
    m_txLevelBox = new RadioSection(radioPane, _("TX &Attenuation"), wxVERTICAL, true);
    auto* txLevelSizer = m_txLevelBox->Content();
    
    wxBoxSizer* txBtnSizer = new wxBoxSizer(wxHORIZONTAL);
    m_btnTxLevelMM = new wxButton(m_txLevelBox, wxID_ANY, wxT("<<"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_btnTxLevelM  = new wxButton(m_txLevelBox, wxID_ANY, wxT("<"),  wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_btnTxLevelP  = new wxButton(m_txLevelBox, wxID_ANY, wxT(">"),  wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_btnTxLevelPP = new wxButton(m_txLevelBox, wxID_ANY, wxT(">>"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_btnTxLevelMM->SetToolTip(_("Decrease output by 1.0dB"));
    m_btnTxLevelM ->SetToolTip(_("Decrease output by 0.2dB"));
    m_btnTxLevelP ->SetToolTip(_("Increase output by 0.2dB"));
    m_btnTxLevelPP->SetToolTip(_("Increase output by 1.0dB"));
    txBtnSizer->Add(m_btnTxLevelMM, 1, static_cast<int>(wxEXPAND), 0);
    txBtnSizer->Add(m_btnTxLevelM,  1, static_cast<int>(wxEXPAND), 0);
    txBtnSizer->Add(m_btnTxLevelP,  1, static_cast<int>(wxEXPAND), 0);
    txBtnSizer->Add(m_btnTxLevelPP, 1, static_cast<int>(wxEXPAND), 0);
    wxString fmtString = wxString::Format(MIC_SPKR_LEVEL_FORMAT_STR, wxNumberFormatter::ToString((double)0, 1), DECIBEL_STR);

    m_txtTxLevelNum = new wxStaticText(m_txLevelBox, wxID_ANY, fmtString, wxDefaultPosition, wxDefaultSize, wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
    m_txtTxLevelNum->SetForegroundColour(HorizonPalette::Text);
    m_txtTxLevelNum->SetToolTip(_("Use mouse scroll wheel to adjust up or down\nRight click for more options"));
    m_txtTxLevelNum->SetMinSize(FromDIP(wxSize(55, -1)));
    m_txLevelBox->HeadingRow()->Add(m_txtTxLevelNum, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(3));

    txLevelSizer->Add(txBtnSizer, 0, static_cast<int>(wxEXPAND), 0);


    
    // Mic/Speaker Level slider
    micSpeakerBox = new RadioSection(radioPane, _("Speaker &Level"), wxVERTICAL, true);
    auto* micSpeakerLevelSizer = micSpeakerBox->Content();
    auto* speakerRow = new wxBoxSizer(wxHORIZONTAL);
    
    // Sliders are integer values, so we're multiplying min/max by 10 here to allow 1 decimal precision.
    m_sliderMicSpkrLevel = new wxSlider(micSpeakerBox, wxID_ANY, 0, -200, 200, wxDefaultPosition, wxDefaultSize);
    m_sliderMicSpkrLevel->SetMinSize(FromDIP(wxSize(95, -1)));
    speakerRow->Add(m_sliderMicSpkrLevel, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    m_sliderMicSpkrLevel->Enable(false);

#if wxUSE_ACCESSIBILITY 
    // Add accessibility class so that the values are read back correctly.
    auto micSpkrSliderAccessibility = new LabelOverrideAccessible([&]() {
        return m_txtMicSpkrLevelNum->GetLabel();
    });
    m_sliderMicSpkrLevel->SetAccessible(micSpkrSliderAccessibility);
#endif // wxUSE_ACCESSIBILITY
    
    fmtString = wxString::Format(MIC_SPKR_LEVEL_FORMAT_STR, wxNumberFormatter::ToString((double)0, 1), DECIBEL_STR);
 
    m_txtMicSpkrLevelNum = new wxStaticText(micSpeakerBox, wxID_ANY, fmtString,
        wxDefaultPosition, wxDefaultSize, wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
    m_txtMicSpkrLevelNum->SetMinSize(FromDIP(wxSize(57, -1)));
    m_txtMicSpkrLevelNum->SetForegroundColour(HorizonPalette::Text);
    speakerRow->Add(m_txtMicSpkrLevelNum, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    micSpeakerLevelSizer->Add(speakerRow, 0, wxEXPAND);
    
    rightSizer->Add(micSpeakerBox, 0, wxEXPAND | wxBOTTOM, sectionGap);
    
    // Frequency text field (PSK Reporter)
    m_freqBox = new RadioSection(radioPane, _("Radio Freq. (MHz)"), wxHORIZONTAL, true);

    auto* reportFrequencySizer = m_freqBox->Content();
    
    //wxStaticText* reportFrequencyUnits = new wxStaticText(m_freqBox, wxID_ANY, wxT(" MHz"), wxDefaultPosition, wxDefaultSize, wxALIGN_LEFT);
    wxBoxSizer* txtReportFreqSizer = new wxBoxSizer(wxVERTICAL);
    
    // A wxComboCtrl with our own list (rather than a native wxComboBox), so
    // that a frequency can be deleted from the open list: with Del on the
    // highlighted one, or from its right-click menu. The list keeps the
    // configured (ascending) order, and only an item actually clicked
    // changes the frequency -- not one the pointer just passed over.
    m_cboReportFrequency = new wxComboCtrl(m_freqBox, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
    m_cboReportFrequency->SetToolTip(_("Press Enter or choose a preset to tune the radio."));
    MsgListPopup::Options freqListOptions;
    freqListOptions.sorted = false;
    freqListOptions.openAbove = false;
    freqListOptions.hoverPicks = false;
    m_reportFrequencyList = new MsgListPopup([this](int item) { OnReportFrequencyItemMenu(item); }, freqListOptions);
    m_cboReportFrequency->SetPopupControl(m_reportFrequencyList);
    m_reportFrequencyList->SetDeleteKeyCallback([this](int item) { OnReportFrequencyItemDelete(item); });
    m_reportFrequencyList->SetPickCallback([this](const wxString& value) {
        m_cboReportFrequency->ChangeValue(value);
        wxCommandEvent picked;
        OnChangeReportFrequency(picked);
    });
    m_cboReportFrequency->SetPopupMaxHeight(300);
    m_cboReportFrequency->SetMinSize(FromDIP(wxSize(132,-1)));
    txtReportFreqSizer->Add(m_cboReportFrequency, 1, wxEXPAND | wxALL, FromDIP(2));
    
    reportFrequencySizer->Add(txtReportFreqSizer, 1, wxEXPAND);
    auto* back = new wxButton(m_freqBox, wxID_ANY, _("Back"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    back->SetToolTip(_("Return to the previous frequency and radio mode."));
    back->Bind(wxEVT_BUTTON, [](wxCommandEvent&) { wxGetApp().frame->ReturnFrequency(); });
    back->Bind(wxEVT_UPDATE_UI, [](wxUpdateUIEvent& event) { event.Enable(wxGetApp().frame->CanReturnFrequency()); });
    reportFrequencySizer->Add(back, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(3));
    //reportFrequencySizer->Add(reportFrequencyUnits, 0, wxALIGN_CENTER_VERTICAL, 1);
    
    rightSizer->Add(m_freqBox, 0, wxEXPAND | wxBOTTOM, sectionGap);
    
    /* new --- */

    //=====================================================
    // Control Toggles box
    //=====================================================
    auto* controlBox = new RadioSection(radioPane, _("Control"), wxVERTICAL, true);
    auto* sbSizer5 = controlBox->Content();

    //-------------------------------
    // Stop/Stop signal processing (rx and tx)
    //-------------------------------
    m_togBtnOnOff = new wxToggleButton(controlBox, wxID_ANY, _("&Start Modem"), wxDefaultPosition, wxDefaultSize, 0);
    m_togBtnOnOff->SetToolTip(_("Begin/End receiving data."));
    wxFont modemFont = m_togBtnOnOff->GetFont();
    modemFont.SetWeight(wxFONTWEIGHT_BOLD);
    m_togBtnOnOff->SetFont(modemFont);
    sbSizer5->Add(m_togBtnOnOff, 0, wxALL | wxEXPAND, sectionGap);

    //------------------------------
    // Analog Passthrough Toggle
    //------------------------------
    m_togBtnAnalog = new wxToggleButton(controlBox, wxID_ANY, _("Switch to A&nalog"), wxDefaultPosition, wxDefaultSize, 0);
    m_togBtnAnalog->SetToolTip(_("Switch the listening mode without retuning the radio."));
    auto analogFont = m_togBtnAnalog->GetFont().Bold();
    analogFont.SetPointSize(analogFont.GetPointSize() + 1);
    m_togBtnAnalog->SetFont(analogFont);
    m_togBtnAnalog->SetMinSize(FromDIP(wxSize(-1, 38)));
    SetModemControlColors(false, false);
    sbSizer5->Add(m_togBtnAnalog, 0, wxALL | wxEXPAND, sectionGap);

    //------------------------------
    // Tune Toggle
    //------------------------------
    m_btnTogTune = new wxToggleButton(radioPane, wxID_ANY, _("&Tune"), wxDefaultPosition, wxDefaultSize, 0);
    m_btnTogTune->SetToolTip(_("Emits 1500 Hz carrier to enable rig/antenna tuning.\nRight click for more options"));

    m_btnTogTune->Enable(false);



    //------------------------------
    // PTT button: Toggle Transmit/Receive mode
    //------------------------------
    auto* pttButtons = new wxBoxSizer(wxHORIZONTAL);
    m_btnHoldPTT = new wxButton(controlBox, wxID_ANY, _("PTT Hold"));
    m_btnHoldPTT->SetName("main.btnHoldPTT");
    m_btnHoldPTT->SetToolTip(_("Hold down to transmit. Release to receive."));
    m_btnHoldPTT->Disable();
    m_btnTogPTT = new wxToggleButton(controlBox, wxID_ANY, _("PTT Lock"));
    m_btnTogPTT->SetToolTip(_("Lock transmit. Click again to receive. Right-click for additional options."));
    pttButtons->Add(m_btnHoldPTT, 1, wxEXPAND | wxRIGHT, FromDIP(4));
    pttButtons->Add(m_btnTogPTT, 1, wxEXPAND);
    const auto& pttAmber = HorizonPalette::Waiting;
    m_btnHoldPTT->SetBackgroundColour(pttAmber);
    m_btnTogPTT->SetBackgroundColour(pttAmber);
#ifndef __APPLE__
    m_btnHoldPTT->SetForegroundColour(*wxBLACK);
    m_btnTogPTT->SetForegroundColour(*wxBLACK);
#endif
    m_btnHoldPTT->SetFont(m_btnHoldPTT->GetFont().Bold());
    m_btnTogPTT->SetFont(m_btnTogPTT->GetFont().Bold());
    m_btnHoldPTT->SetMinSize(FromDIP(wxSize(81, 27)));
    m_btnTogPTT->SetMinSize(FromDIP(wxSize(81, 27)));
    m_togBtnOnOff->SetMinSize(FromDIP(wxSize(-1, 32)));
    auto* meterRow = new wxBoxSizer(wxHORIZONTAL);
    const wxString meterNames[] = {"SWR", "PWR", "ALC"};
    const wxString meterTips[] = {
        _("Standing wave ratio measured by the radio during TX."),
        _("RF output during TX. Watts when supported, otherwise the radio's power-meter percentage."),
        _("ALC measured by the radio during TX.")
    };
    for (size_t i = 0; i < 3; ++i)
    {
        auto* card = new wxPanel(controlBox);
        card->SetBackgroundColour(HorizonPalette::Well);
        card->SetToolTip(meterTips[i]);
        auto* values = new wxBoxSizer(wxVERTICAL);
        auto* caption = new wxStaticText(card, wxID_ANY, meterNames[i]);
        caption->SetForegroundColour(HorizonPalette::Selected);
        caption->SetFont(caption->GetFont().Bold());
        m_txMeterValues[i] = new wxStaticText(card, wxID_ANY, wxS("\u2014"), wxDefaultPosition,
            wxDefaultSize, wxALIGN_CENTER_HORIZONTAL | wxST_NO_AUTORESIZE);
        m_txMeterValues[i]->SetName("main.meter" + meterNames[i]);
        m_txMeterValues[i]->SetForegroundColour(HorizonPalette::Text);
        auto meterFont = m_txMeterValues[i]->GetFont().Bold();
        meterFont.SetPointSize(meterFont.GetPointSize() + 3);
        meterFont.SetFamily(wxFONTFAMILY_TELETYPE);
        m_txMeterValues[i]->SetFont(meterFont);
        m_txMeterValues[i]->SetMinSize(FromDIP(wxSize(45, -1)));
        values->AddStretchSpacer();
        values->Add(caption, 0, wxALIGN_CENTER_HORIZONTAL | wxTOP, FromDIP(1));
        values->Add(m_txMeterValues[i], 0, wxEXPAND | wxBOTTOM, FromDIP(1));
        values->AddStretchSpacer();
        card->SetSizer(values);
        meterRow->Add(card, 1, wxEXPAND | wxRIGHT, i < 2 ? FromDIP(3) : 0);
    }

    sbSizer5->Insert(1, meterRow, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, sectionGap);
    sbSizer5->Insert(2, pttButtons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, sectionGap);

    rightSizer->Insert(0, controlBox, 0, wxEXPAND | wxBOTTOM, sectionGap);

    auto addSectionHeading = [this, radioPane, sectionGap](const wxString& title) {
        auto* heading = new wxStaticText(radioPane, wxID_ANY, title);
        heading->SetFont(heading->GetFont().Bold());
        rightSizer->Add(heading, 0, wxEXPAND | wxALL, sectionGap);
    };
    auto* radioToolsGroup = new wxBoxSizer(wxVERTICAL);
    auto* radioToolsRow = new wxBoxSizer(wxHORIZONTAL);
    auto* radioToolsLabel = new wxStaticText(radioPane, wxID_ANY, _("Radio tools"));
    radioToolsLabel->SetFont(radioToolsLabel->GetFont().Bold());
    radioToolsRow->Add(radioToolsLabel, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, sectionGap);
    radioToolsRow->Add(m_btnTogTune, 1, wxEXPAND | wxLEFT, sectionGap);
    radioToolsGroup->Add(radioToolsRow, 0, wxEXPAND | wxBOTTOM, sectionGap);
    radioToolsGroup->Add(m_txLevelBox, 0, wxEXPAND);
    rightSizer->Add(radioToolsGroup, 0, wxEXPAND | wxBOTTOM, sectionGap);
    addSectionHeading(_("Equalizers"));
    auto addCompactEq = [this, radioPane, sectionGap](CompactEq& eq, const wxString& title, const wxString& prefix,
        const wxString& tooltip, int tab) {
        eq.panel = new wxPanel(radioPane);
        eq.panel->SetName(prefix);
        eq.panel->SetBackgroundColour(HorizonPalette::Card);
        auto* micEqBox = eq.panel;
        auto* micEq = new wxBoxSizer(wxVERTICAL);
        auto eqHeader = new wxBoxSizer(wxHORIZONTAL);
        auto* direction = new wxStaticText(micEqBox, wxID_ANY, tab == 1 ? wxS("\u2191") : wxS("\u2193"));
        direction->SetFont(direction->GetFont().Bold());
        direction->SetForegroundColour(tab == 1 ? HorizonPalette::Waiting : HorizonPalette::Selected);
        direction->SetToolTip(tab == 1 ? _("Transmit audio") : _("Receive audio"));
        eqHeader->Add(direction, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(3));
        eq.enabled = new wxCheckBox(micEqBox, wxID_ANY, title);
        eq.enabled->SetName(prefix + "Enabled");
        eq.enabled->SetFont(eq.enabled->GetFont().Bold());
        eq.enabled->SetForegroundColour(HorizonPalette::Text);
        auto eqAdvanced = new wxButton(micEqBox, wxID_ANY, _("More..."), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        eqAdvanced->SetName(prefix + "Advanced");
        eqAdvanced->SetToolTip(tooltip);
        eqAdvanced->Bind(wxEVT_BUTTON, [this, tab](wxCommandEvent& event) { event.SetInt(tab); OnToolsFilter(event); });
        eqHeader->Add(eq.enabled, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
        eq.compare = new wxButton(micEqBox, wxID_ANY, _("Set A"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        eq.compare->SetToolTip(_("Save the current gains as A, edit the sliders, then switch between A and B."));
        eqHeader->Add(eq.compare, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(3));
        eqHeader->Add(eqAdvanced, 0, wxALIGN_CENTER_VERTICAL);
        micEq->Add(eqHeader, 0, wxEXPAND | wxALL, sectionGap);
        const wxString bands[] = {_("Bass"), _("Mid"), _("Treble")};
        const char* ids[] = {"bass", "mid", "treble"};
        for (int i = 0; i < 3; ++i)
        {
            auto band = new wxBoxSizer(wxHORIZONTAL);
            auto label = new wxStaticText(micEqBox, wxID_ANY, bands[i],
                wxDefaultPosition, FromDIP(wxSize(40, -1)), wxST_NO_AUTORESIZE);
            label->SetForegroundColour(HorizonPalette::Muted);
            eq.gain[i] = new HorizonEqSlider(micEqBox);
            eq.gain[i]->SetMinSize(FromDIP(wxSize(54, -1)));
            eq.gain[i]->SetPageSize(10);
            eq.gain[i]->SetTick(0);
            eq.gain[i]->SetName(prefix + "." + ids[i]);
            eq.gain[i]->SetToolTip(bands[i] + " (-20 to +20 dB)");
            eq.value[i] = new wxStaticText(micEqBox, wxID_ANY, "0.0",
                wxDefaultPosition, FromDIP(wxSize(48, -1)), wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
            eq.value[i]->SetForegroundColour(HorizonPalette::Text);
            band->Add(label, 0, wxALIGN_CENTER_VERTICAL);
            band->Add(eq.gain[i], 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(3));
            band->Add(eq.value[i], 0, wxALIGN_CENTER_VERTICAL);
            micEq->Add(band, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(4));
        }
        eq.curve = new wxPanel(micEqBox);
        eq.curve->SetBackgroundStyle(wxBG_STYLE_PAINT);
        eq.curve->SetMinSize(FromDIP(wxSize(-1, 9)));
        eq.curve->SetToolTip(_("Bass, mid and treble gain preview. The grey line shows the saved A/B setting."));
        micEq->Add(eq.curve, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(4));
        eq.panel->SetSizer(micEq);
        rightSizer->Add(eq.panel, 1, wxEXPAND | wxBOTTOM, sectionGap);
    };
    addCompactEq(m_micEq, _("Mic EQ"), "main.micEq",
        _("Open the microphone equaliser to adjust frequency and Q."), 1);
    addCompactEq(m_rxEq, _("RX EQ"), "main.rxEq",
        _("Open the speaker equaliser to adjust frequency and Q."), 2);


    const int scrollBarWidth = wxSystemSettings::GetMetric(wxSYS_VSCROLL_X, radioPane);
    radioPane->SetMinSize(wxSize(std::max(FromDIP(195),
        rightSizer->GetMinSize().x + std::max(0, scrollBarWidth) + FromDIP(2)), -1));
    const auto fitControlRows = [this, radioPane, meterRow, pttButtons] {
        // The meters and PTT share spare height with the equalizers.
        meterRow->SetMinSize(wxDefaultSize);
        pttButtons->SetMinSize(wxDefaultSize);
        const int spare = std::max(0, radioPane->GetClientSize().y - rightSizer->GetMinSize().y);
        const int meterHeight = meterRow->GetMinSize().y + std::min(spare / 4, FromDIP(46));
        const int pttHeight = pttButtons->GetMinSize().y + std::min(spare / 4, FromDIP(30));
        meterRow->SetMinSize(-1, meterHeight);
        pttButtons->SetMinSize(-1, pttHeight);
        radioPane->Layout();
    };
    radioPane->Bind(wxEVT_SIZE, [fitControlRows](wxSizeEvent& event) {
        fitControlRows();
        event.Skip();
    });
    radioPane->CallAfter(fitControlRows);
    workspace->Add(radioPane, 0, wxEXPAND | wxLEFT, spacing);
    dashboard->Add(workspace, 1, wxEXPAND | wxALL, spacing);
    m_qrzPanel = new QrzPanel(m_panel);
    dashboard->Add(m_qrzPanel, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, spacing);
    auto* bookStats = new QrzLogbookStats(m_panel);
    bookStats->Hide();
    m_qrzPanel->SetLogbookUpdate([bookStats](wxString call, wxString status, const QrzFreeDvLog::Counts& counts) {
        bookStats->SetStatistics(std::move(call), std::move(status), counts);
    });
    // Anchor the history in spare space; its size never becomes a sizer minimum.
    m_panel->Bind(wxEVT_UPDATE_UI, [this, bookStats, alcBox, logBox](wxUpdateUIEvent& event) {
        event.Skip();
        const auto alc = alcBox->GetRect();
        const int afterLogging = std::max(alc.GetBottom(), logBox->GetRect().GetBottom());
        const int bottom = statsPane->IsShown() ? std::max(afterLogging, statsPane->GetRect().GetBottom()) : afterLogging;
        const int gap = FromDIP(4);
        const int height = m_qrzPanel->GetPosition().y - bottom - 2 * gap;
        if (height >= FromDIP(65) && alc.width >= FromDIP(90))
        {
            const wxRect area(alc.x, bottom + gap, alc.width, height);
            if (bookStats->GetRect() != area) bookStats->SetSize(area);
            bookStats->Show();
        }
        else
        {
            bookStats->Hide();
        }
    });
    
    m_panel->SetSizer(dashboard);
    // The sidebars wrap when the available height changes. Their transient
    // best size during startup is not the minimum width of the radio pane.
#if wxCHECK_VERSION(3,1,0)
    m_panel->SetMinSize(FromDIP(wxSize(720, 440)));
#else
    m_panel->SetMinSize(wxSize(720, 440));
#endif
    m_workspaceSplitter->Initialize(m_panel);
    m_workspaceSplitter->Bind(wxEVT_SPLITTER_DOUBLECLICKED, [](wxSplitterEvent& event) {
        event.Veto();
    });
    this->Layout();

    m_statusBar1 = this->CreateStatusBar(1, wxSTB_DEFAULT_STYLE, wxID_ANY);

    //=====================================================
    // End of layout
    //=====================================================
    
    //-------------------
    // Window names, used by GUI test scripts to find controls (see test/gui).
    //-------------------
    SetName("main");
    m_gaugeSNR->SetName("main.gaugeSNR");
    m_textSNR->SetName("main.textSNR");
    m_ckboxSNR->SetName("main.ckboxSNR");
    m_gaugeLevel->SetName("main.gaugeLevel");
    m_sliderMicInputGain->SetName("main.sliderMicInputGain");
    m_textMicInputGain->SetName("main.textMicInputGain");
    m_textSync->SetName("main.textSync");
    m_textCurrentDecodeMode->SetName("main.textCurrentDecodeMode");
    m_btnCenterRx->SetName("main.btnCenterRx");
    m_audioRecord->SetName("main.btnRecord");
    m_logQSO->SetName("main.btnLogQSO");
    m_BtnBerReset->SetName("main.btnBerReset");
    m_textBits->SetName("main.textBits");
    m_textErrors->SetName("main.textErrors");
    m_textBER->SetName("main.textBER");
    m_textResyncs->SetName("main.textResyncs");
    m_textClockOffset->SetName("main.textClockOffset");
    m_textFreqOffset->SetName("main.textFreqOffset");
    m_textSyncMetric->SetName("main.textSyncMetric");
    m_textCodec2Var->SetName("main.textCodec2Var");
    m_auiNbookCtrl->SetName("main.notebook");
    m_txtModeStatus->SetName("main.textModeStatus");
    m_BtnCallSignReset->SetName("main.btnCallSignReset");
    m_txtCtrlCallSign->SetName("main.textCallSign");
    m_cboLastReportedCallsigns->SetName("main.cboLastReportedCallsigns");
    m_lastReportedCallsignListView->SetName("main.listLastReportedCallsigns");
    m_btnTxLevelMM->SetName("main.btnTxLevelDecrBig");
    m_btnTxLevelM->SetName("main.btnTxLevelDecr");
    m_btnTxLevelP->SetName("main.btnTxLevelIncr");
    m_btnTxLevelPP->SetName("main.btnTxLevelIncrBig");
    m_txtTxLevelNum->SetName("main.textTxLevel");
    m_sliderTxDrive->SetName("main.sliderTxDrive");
    m_textAlcDrive->SetName("main.textAlcDrive");
    m_sliderMicSpkrLevel->SetName("main.sliderMicSpkrLevel");
    m_txtMicSpkrLevelNum->SetName("main.textMicSpkrLevel");
    m_cboReportFrequency->SetName("main.cboReportFrequency");
    m_reportFrequencyList->SetName("main.lbReportFrequencies");
    m_togBtnOnOff->SetName("main.btnOnOff");
    m_togBtnAnalog->SetName("main.btnAnalog");
    m_btnTogTune->SetName("main.btnTune");
    m_btnTogPTT->SetName("main.btnPTT");
    m_txLevelBox->SetName("main.boxTxLevel");
    micSpeakerBox->SetName("main.boxMicSpkrLevel");
    m_freqBox->SetName("main.boxReportFrequency");

    //-------------------
    // Tab ordering for accessibility
    //-------------------
    m_auiNbookCtrl->MoveBeforeInTabOrder(m_BtnCallSignReset);
    controlBox->MoveBeforeInTabOrder(m_txLevelBox);
    
    m_togBtnOnOff->MoveBeforeInTabOrder(m_togBtnAnalog);
    m_togBtnAnalog->MoveBeforeInTabOrder(m_btnTogTune);
    
    //-------------------
    // Connect Events
    //-------------------
    this->Connect(wxEVT_CLOSE_WINDOW, wxCloseEventHandler(TopFrame::topFrame_OnClose));
    this->Connect(wxEVT_PAINT, wxPaintEventHandler(TopFrame::topFrame_OnPaint));
    this->Connect(wxEVT_SIZE, wxSizeEventHandler(TopFrame::topFrame_OnSize));
    this->Connect(wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::topFrame_OnUpdateUI));
    this->Connect(wxEVT_ACTIVATE, wxActivateEventHandler(TopFrame::OnActivateWindow));
    this->Connect(wxEVT_SYS_COLOUR_CHANGED, wxSysColourChangedEventHandler(TopFrame::OnSystemColorChanged));
    this->Connect(m_menuItemExit->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnExit));

    this->Connect(m_menuItemSetupWizard->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsSetupWizard));
    this->Connect(m_menuItemSetupWizard->GetId(), wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsSetupWizardUI));
    this->Connect(m_menuItemFilter->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsFilter));
    this->Connect(m_menuItemFilter->GetId(), wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsFilterUI));
    this->Connect(wxID_PREFERENCES, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsOptions));
    this->Connect(wxID_PREFERENCES, wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsOptionsUI));

    this->Connect(m_menuItemPlayFileFromRadio->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnPlayFileFromRadio));

    this->Connect(m_menuItemExportConfig->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsExportConfig));
    this->Connect(m_menuItemExportConfig->GetId(), wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsExportConfigUI));
    this->Connect(m_menuItemImportConfig->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsImportConfig));
    this->Connect(m_menuItemImportConfig->GetId(), wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsImportConfigUI));
    this->Connect(m_menuItemLoadDefaultConfig->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsLoadDefaultConfig));
    this->Connect(m_menuItemLoadDefaultConfig->GetId(), wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsLoadDefaultConfigUI));

    this->Connect(wxID_ABOUT, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnHelpAbout));
    
    
    m_ckboxSNR->Connect(wxEVT_COMMAND_CHECKBOX_CLICKED, wxCommandEventHandler(TopFrame::OnCheckSNRClick), NULL, this);

    m_audioRecord->Connect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnRecord), NULL, this);

    m_logQSO->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnLogQSO), NULL, this);
    
    m_togBtnOnOff->Connect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnOnOff), NULL, this);
    m_togBtnAnalog->Connect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnAnalogClick), NULL, this);
    m_btnTogPTT->Connect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnPTT), NULL, this);

#if defined(__WXGTK__)
    // wxGTK fires wxEVT_CONTEXT_MENU on button-press for these widgets,
    // causing GTK to dismiss PopupMenu on button release; use RIGHT_UP
    // instead. MSW/OSX are unaffected (MSW generates the event on
    // button-up already; OSX uses ctrl-click), so this is GTK-specific.
    // Confirmed present on both wxGTK 3.2 and 3.3+, unlike the windowless
    // widget case below, so no version gate here.
    m_btnTogPTT->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { wxContextMenuEvent ctx; OnTogBtnPTTRightClick(ctx); });
#else
    m_btnTogPTT->Connect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(TopFrame::OnTogBtnPTTRightClick), NULL, this);
#endif

    m_BtnCallSignReset->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnCallSignReset), NULL, this);
    m_BtnBerReset->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnBerReset), NULL, this);
    m_btnCenterRx->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnCenterRx), NULL, this);

        
    m_btnTxLevelMM->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTxLevelDecrBig), NULL, this);
    m_btnTxLevelM->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTxLevelDecr), NULL, this);
    m_btnTxLevelP->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTxLevelIncr), NULL, this);
    m_btnTxLevelPP->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTxLevelIncrBig), NULL, this);

    m_txLevelBox->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(TopFrame::OnTxLevelMouseWheel), NULL, this);
    m_txtTxLevelNum->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(TopFrame::OnTxLevelMouseWheel), NULL, this);
    m_btnTxLevelMM->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(TopFrame::OnTxLevelMouseWheel), NULL, this);
    m_btnTxLevelM->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(TopFrame::OnTxLevelMouseWheel), NULL, this);
    m_btnTxLevelP->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(TopFrame::OnTxLevelMouseWheel), NULL, this);
    m_btnTxLevelPP->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(TopFrame::OnTxLevelMouseWheel), NULL, this);
    m_btnTogTune->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(TopFrame::OnTxLevelMouseWheel), NULL, this);

    // Right-click menu on the frequency box (adding it to the list), in
    // place of the text entry's own. GTK opens the entry's menu on
    // button-press, so take the press and show ours on release.
    for (wxWindow* window : { static_cast<wxWindow*>(m_cboReportFrequency),
                              static_cast<wxWindow*>(m_cboReportFrequency->GetTextCtrl()) })
    {
#if defined(__WXGTK__)
        window->Bind(wxEVT_RIGHT_DOWN, [](wxMouseEvent&) { });
        window->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { wxContextMenuEvent ctx; OnReportFrequencyContextMenu(ctx); });
#else
        window->Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& ctx) { OnReportFrequencyContextMenu(ctx); });
#endif
    }

#if wxCHECK_VERSION(3, 3, 0) && defined(__WXGTK__)
    // wxGTK 3.3+ fires wxEVT_CONTEXT_MENU on button-press for these widget types,
    // causing GTK to dismiss PopupMenu on button release; use RIGHT_UP instead.
    // MSW/OSX are unaffected (MSW generates the event on button-up already;
    // OSX uses ctrl-click), so this is GTK-specific.
    m_txLevelBox->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { wxContextMenuEvent ctx; OnTxLevelContextMenu(ctx); });
    m_txtTxLevelNum->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { wxContextMenuEvent ctx; OnTxLevelContextMenu(ctx); });
    m_btnTogTune->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { wxContextMenuEvent ctx; OnTuneAttenContextMenu(ctx); });
#else
    // wxGTK < 3.3 does not generate RIGHT_UP for windowless widget types
    // (wxStaticBox, wxStaticText); CONTEXT_MENU works without the dismiss issue.
    // (Also used as-is on MSW/OSX regardless of wx version -- see above.)
    m_txLevelBox->Connect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(TopFrame::OnTxLevelContextMenu), NULL, this);
    m_txtTxLevelNum->Connect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(TopFrame::OnTxLevelContextMenu), NULL, this);
    m_btnTogTune->Connect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(TopFrame::OnTuneAttenContextMenu), NULL, this);
#endif

    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_TOP, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_BOTTOM, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_LINEUP, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_LINEDOWN, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_PAGEUP, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_PAGEDOWN, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_THUMBTRACK, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_THUMBRELEASE, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_BOTTOM, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_CHANGED, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_SCROLL_TOP, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Connect(wxEVT_MIDDLE_DOWN, wxMouseEventHandler(TopFrame::OnResetMicSpkrLevel), NULL, this);
    m_txtMicSpkrLevelNum->Connect(wxEVT_MIDDLE_DOWN, wxMouseEventHandler(TopFrame::OnResetMicSpkrLevel), NULL, this);

    m_cboReportFrequency->Connect(wxEVT_TEXT_ENTER, wxCommandEventHandler(TopFrame::OnChangeReportFrequency), NULL, this);
    m_cboReportFrequency->Connect(wxEVT_TEXT, wxCommandEventHandler(TopFrame::OnChangeReportFrequencyVerify), NULL, this);
    m_cboReportFrequency->Connect(wxEVT_SET_FOCUS, wxFocusEventHandler(TopFrame::OnReportFrequencySetFocus), NULL, this);
    m_cboReportFrequency->Connect(wxEVT_KILL_FOCUS, wxFocusEventHandler(TopFrame::OnReportFrequencyKillFocus), NULL, this);
    
    m_cboLastReportedCallsigns->Connect(wxEVT_COMBOBOX_DROPDOWN, wxCommandEventHandler(TopFrame::OnOpenCallsignList), NULL, this);
    m_cboLastReportedCallsigns->Connect(wxEVT_COMBOBOX_CLOSEUP, wxCommandEventHandler(TopFrame::OnCloseCallsignList), NULL, this);
    m_cboLastReportedCallsigns->Connect(wxEVT_RIGHT_DOWN, wxMouseEventHandler(TopFrame::OnRightClickCallsignList), NULL, this);


    m_btnTogTune->Connect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnTune), NULL, this);
}

void TopFrame::ShowPayPalDonation()
{
    wxDialog dialog(this, wxID_ANY, _("Donate with PayPal"));
    dialog.SetName("paypal.donation");
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* description = new wxStaticText(&dialog, wxID_ANY, _("Support Horizon FREEDV by donating to HB9TIH Marco."));
    layout->Add(description, 0, wxALL | wxALIGN_CENTER_HORIZONTAL, FromDIP(12));

    const auto path = HorizonAssets::InstalledFile("horizon-paypal.png");
    if (wxFileExists(path))
    {
        const wxImage qr(path, wxBITMAP_TYPE_PNG);
        if (qr.IsOk())
        {
            const int size = FromDIP(350);
            auto* code = new wxStaticBitmap(&dialog, wxID_ANY, wxBitmap(qr.Scale(size, size, wxIMAGE_QUALITY_HIGH)));
            code->SetName("paypal.qr");
            layout->Add(code, 0, wxLEFT | wxRIGHT | wxALIGN_CENTER_HORIZONTAL, FromDIP(12));
        }
    }
    auto* link = new wxHyperlinkCtrl(&dialog, wxID_ANY, _("Open PayPal"),
        "https://www.paypal.com/qrcodes/managed/a23d2197-7aac-4e3f-a473-43566295c475?utm_source=consweb_more");
    layout->Add(link, 0, wxALL | wxALIGN_CENTER_HORIZONTAL, FromDIP(12));
    layout->Add(dialog.CreateStdDialogButtonSizer(wxCLOSE), 0, wxEXPAND | wxALL, FromDIP(8));
    dialog.Bind(wxEVT_BUTTON, [&dialog](wxCommandEvent&) { dialog.EndModal(wxID_CLOSE); }, wxID_CLOSE);
    dialog.SetSizerAndFit(layout);
    dialog.CentreOnParent();
    dialog.ShowModal();
}

wxPanel* TopFrame::CreateHeaderMenus(wxWindow* parent, bool reporter)
{
#ifdef __WXMSW__
    auto panel = new wxPanel(parent);
    panel->SetBackgroundColour(parent->GetBackgroundColour());
    auto row = new wxBoxSizer(wxHORIZONTAL);
    auto button = new wxButton(panel, wxID_ANY, _("Settings"),
        wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT | wxBORDER_NONE);
    button->SetName(reporter ? "header.reporter.settings" : "header.menu.settings");
    button->SetToolTip(_("Open File, Settings, Tools and About."));
    button->Bind(wxEVT_BUTTON, [this, button](wxCommandEvent&) {
        wxGetApp().frame->RefreshVoiceKeyerMenu();
        wxMenu popup;
        const auto copyItems = [](auto& copy, wxMenu& destination, const wxMenu& source) -> void {
            for (const auto* item : source.GetMenuItems())
            {
                if (item->IsSeparator())
                {
                    destination.AppendSeparator();
                    continue;
                }

                wxMenu* submenu = nullptr;
                if (const auto* original = item->GetSubMenu())
                {
                    submenu = new wxMenu;
                    copy(copy, *submenu, *original);
                }

                auto* entry = new wxMenuItem(&destination, item->GetId(),
                    item->GetItemLabel(), item->GetHelp(), item->GetKind(), submenu);
                destination.Append(entry);
                entry->Enable(item->IsEnabled());
                if (entry->IsCheckable()) entry->Check(item->IsChecked());
            }
        };

        for (size_t i = 0; i < m_menubarMain->GetMenuCount(); ++i)
        {
            if (m_menubarMain->GetMenu(i) == help)
            {
                popup.Append(wxID_ABOUT, _("About"));
                continue;
            }
            auto* section = new wxMenu;
            copyItems(copyItems, *section, *m_menubarMain->GetMenu(i));
            popup.AppendSubMenu(section, m_menubarMain->GetMenuLabel(i));
        }

        popup.Bind(wxEVT_MENU, [this](wxCommandEvent& event) {
            if (auto* original = m_menubarMain->FindItem(event.GetId()); original && original->IsCheckable())
            {
                original->Check(event.IsChecked());
            }
            event.Skip();
        });
        ShowPopupMenu(this, &popup, ScreenToClient(button->ClientToScreen(wxPoint(0, button->GetSize().y))));
    });
    row->Add(button, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(2));
    panel->SetSizer(row);
    return panel;
#else
    (void)parent;
    (void)reporter;
    return nullptr;
#endif
}

void TopFrame::RelocateHeaderMenus(bool reporterVisible)
{
    if (m_bannerMenus)
    {
        m_bannerMenus->Show(!reporterVisible);
        m_bannerMenus->GetParent()->Layout();
    }
}

void TopFrame::DimQrzSelection()
{
    if (m_qrzPanel)
        m_qrzPanel->SetSelectionVisible(false);
}

void TopFrame::ShowQrzStation(const wxString& call, const wxString& grid, uint64_t frequency,
    const wxString& homeGrid, bool metric)
{
    m_qrzPanel->SelectStation(call, grid, frequency, homeGrid, metric);
}

TopFrame::~TopFrame()
{
    //-------------------
    // Disconnect Events
    //-------------------   
    this->Disconnect(wxEVT_CLOSE_WINDOW, wxCloseEventHandler(TopFrame::topFrame_OnClose));
    this->Disconnect(wxEVT_PAINT, wxPaintEventHandler(TopFrame::topFrame_OnPaint));
    this->Disconnect(wxEVT_SIZE, wxSizeEventHandler(TopFrame::topFrame_OnSize));
    this->Disconnect(wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::topFrame_OnUpdateUI));
    this->Disconnect(wxEVT_ACTIVATE, wxActivateEventHandler(TopFrame::OnActivateWindow));
    this->Disconnect(ID_EXIT, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnExit));
    this->Disconnect(wxID_ANY, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsSetupWizard));
    this->Disconnect(wxID_ANY, wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsSetupWizardUI));
    this->Disconnect(wxID_ANY, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsFilter));
    this->Disconnect(wxID_ANY, wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsFilterUI));
    this->Disconnect(wxID_PREFERENCES, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsOptions));
    this->Disconnect(wxID_PREFERENCES, wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsOptionsUI));

    this->Disconnect(wxID_ANY, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnPlayFileFromRadio));

    this->Disconnect(wxID_ANY, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsExportConfig));
    this->Disconnect(wxID_ANY, wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsExportConfigUI));
    this->Disconnect(wxID_ANY, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsImportConfig));
    this->Disconnect(wxID_ANY, wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsImportConfigUI));
    this->Disconnect(wxID_ANY, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnToolsLoadDefaultConfig));
    this->Disconnect(wxID_ANY, wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnToolsLoadDefaultConfigUI));

    this->Disconnect(wxID_ANY, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnHelpCheckUpdates));
    this->Disconnect(wxID_ANY, wxEVT_UPDATE_UI, wxUpdateUIEventHandler(TopFrame::OnHelpCheckUpdatesUI));
    this->Disconnect(wxID_ABOUT, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnHelpAbout));
    this->Disconnect(wxID_ANY, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(TopFrame::OnHelpManual));
    
    m_togBtnOnOff->Disconnect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnOnOff), NULL, this);
    m_togBtnAnalog->Disconnect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnAnalogClick), NULL, this);
    m_btnTogPTT->Disconnect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnPTT), NULL, this);
#if !defined(__WXGTK__)
    m_btnTogPTT->Disconnect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(TopFrame::OnTogBtnPTTRightClick), NULL, this);
#endif
    
    m_btnCenterRx->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnCenterRx), NULL, this);

    m_audioRecord->Disconnect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnRecord), NULL, this);
    
    m_logQSO->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnLogQSO), NULL, this);
        
    m_btnTxLevelMM->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTxLevelDecrBig), NULL, this);
    m_btnTxLevelM->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTxLevelDecr), NULL, this);
    m_btnTxLevelP->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTxLevelIncr), NULL, this);
    m_btnTxLevelPP->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTxLevelIncrBig), NULL, this);
#if !(wxCHECK_VERSION(3, 3, 0) && defined(__WXGTK__))
    m_txLevelBox->Disconnect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(TopFrame::OnTxLevelContextMenu), NULL, this);
    m_txtTxLevelNum->Disconnect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(TopFrame::OnTxLevelContextMenu), NULL, this);
    m_btnTogTune->Disconnect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(TopFrame::OnTuneAttenContextMenu), NULL, this);
#endif

    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_TOP, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_BOTTOM, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_LINEUP, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_LINEDOWN, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_PAGEUP, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_PAGEDOWN, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_THUMBTRACK, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_THUMBRELEASE, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_BOTTOM, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_CHANGED, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_SCROLL_TOP, wxScrollEventHandler(TopFrame::OnChangeMicSpkrLevel), NULL, this);
    m_sliderMicSpkrLevel->Disconnect(wxEVT_MIDDLE_DOWN, wxMouseEventHandler(TopFrame::OnResetMicSpkrLevel), NULL, this);
    m_txtMicSpkrLevelNum->Disconnect(wxEVT_MIDDLE_DOWN, wxMouseEventHandler(TopFrame::OnResetMicSpkrLevel), NULL, this);
    
    m_cboReportFrequency->Disconnect(wxEVT_TEXT_ENTER, wxCommandEventHandler(TopFrame::OnChangeReportFrequency), NULL, this);
    m_cboReportFrequency->Disconnect(wxEVT_TEXT, wxCommandEventHandler(TopFrame::OnChangeReportFrequencyVerify), NULL, this);
    
    m_cboReportFrequency->Disconnect(wxEVT_SET_FOCUS, wxFocusEventHandler(TopFrame::OnReportFrequencySetFocus), NULL, this);
    m_cboReportFrequency->Disconnect(wxEVT_KILL_FOCUS, wxFocusEventHandler(TopFrame::OnReportFrequencyKillFocus), NULL, this);

    m_cboLastReportedCallsigns->Disconnect(wxEVT_RIGHT_DOWN, wxMouseEventHandler(TopFrame::OnRightClickCallsignList), NULL, this);
    m_cboLastReportedCallsigns->Disconnect(wxEVT_COMBOBOX_DROPDOWN, wxCommandEventHandler(TopFrame::OnOpenCallsignList), NULL, this);
    m_cboLastReportedCallsigns->Disconnect(wxEVT_COMBOBOX_CLOSEUP, wxCommandEventHandler(TopFrame::OnCloseCallsignList), NULL, this);


    m_btnTogTune->Disconnect(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, wxCommandEventHandler(TopFrame::OnTogBtnTune), NULL, this);
}
