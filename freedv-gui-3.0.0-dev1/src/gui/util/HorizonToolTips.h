#pragma once

#include "HorizonPalette.h"
#include <cstdlib>
#include <wx/eventfilter.h>
#include <wx/popupwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/timer.h>
#include <wx/tooltip.h>
#include <wx/utils.h>
#include <wx/weakref.h>

#if wxUSE_POPUPWIN && wxUSE_TOOLTIPS
class HorizonToolTips final : public wxPopupWindow, private wxEventFilter
{
public:
    explicit HorizonToolTips(wxWindow* parent) : wxPopupWindow(parent, wxBORDER_SIMPLE), timer_(this)
    {
        SetName("horizon.toolTip");
        SetBackgroundColour(HorizonPalette::Banner);
        label_ = new wxStaticText(this, wxID_ANY, wxEmptyString);
        label_->SetForegroundColour(HorizonPalette::Waiting);
        label_->SetFont(label_->GetFont().Larger().Bold());
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        sizer->Add(label_, 0, wxALL, FromDIP(9));
        SetSizer(sizer);
        wxToolTip::Enable(false);
        wxEvtHandler::AddFilter(this);
        Bind(wxEVT_TIMER, &HorizonToolTips::OnTimer, this);
    }

    ~HorizonToolTips() override { wxEvtHandler::RemoveFilter(this); }

private:
    int FilterEvent(wxEvent& event) override
    {
        const auto type = event.GetEventType();
        if (type == wxEVT_MOTION || type == wxEVT_ENTER_WINDOW)
        {
            auto* window = dynamic_cast<wxWindow*>(event.GetEventObject());
            if (window && window != this && !IsDescendant(window))
            {
                const auto& mouse = static_cast<const wxMouseEvent&>(event);
                const auto point = window->ClientToScreen(mouse.GetPosition());
                const auto delta = point - pointer_;
                if (mouse.Dragging()) Dismiss();
                else if (window != target_.get() || std::abs(delta.x) + std::abs(delta.y) > FromDIP(4))
                {
                    Dismiss();
                    target_ = window;
                    pointer_ = point;
                    timer_.StartOnce(600);
                }
            }
        }
        else if (type == wxEVT_LEAVE_WINDOW || type == wxEVT_LEFT_DOWN || type == wxEVT_RIGHT_DOWN ||
            type == wxEVT_MOUSEWHEEL || type == wxEVT_KEY_DOWN || type == wxEVT_CLOSE_WINDOW)
            Dismiss();
        return Event_Skip;
    }

    void Dismiss()
    {
        target_ = nullptr;
        timer_.Stop();
        if (IsShown()) Hide();
    }

    void OnTimer(wxTimerEvent&)
    {
        for (auto* window = target_.get(); window && window->IsShownOnScreen(); window = window->GetParent())
        {
            const auto tip = window->GetToolTipText();
            if (!tip.empty())
            {
                label_->SetLabelText(tip);
                label_->Wrap(FromDIP(420));
                Fit();
                Position(pointer_ + wxPoint(FromDIP(10), FromDIP(20)), wxSize(0, 0));
                Show();
                break;
            }
            if (window->IsTopLevel()) break;
        }
    }

    wxTimer timer_;
    wxStaticText* label_;
    wxWeakRef<wxWindow> target_;
    wxPoint pointer_;
};
#endif
