//=========================================================================
// Name:            OmniRigController.cpp
// Purpose:         Interface for control via OmniRig.
//
// Authors:         Mooneer Salem
// License:
//
//  All rights reserved.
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
//=========================================================================

#include <climits>
#include <iostream>
#include <sstream>
#include <chrono>
#include <cassert>
#include <future>
#include "OmniRigController.h"

#include "../../util/logging/ulog.h"

using namespace std::chrono_literals;

#define OMNI_RIG_WAIT_TIME (200ms)

OmniRigController::OmniRigController(int rigId, bool restoreOnDisconnect, bool freqOnly)
    : ThreadedObject("OmniRig")
    , rigId_(rigId)
    , omniRig_(nullptr)
    , rig_(nullptr)
    , origFreq_(0)
    , origMode_(PM_UNKNOWN)
    , currFreq_(0)
    , currMode_(UNKNOWN)
    , restoreOnDisconnect_(restoreOnDisconnect)
    , writableParams_(0)
    , freqOnly_(freqOnly)
    , rigResponseTime_(0)
    , destroying_(false)
    , pttSet_(false)
{
    // empty
}

OmniRigController::~OmniRigController()
{
    destroying_ = true;

    // Disconnect in a synchronous fashion before killing our thread.
    std::shared_ptr<std::promise<void>> prom = std::make_shared<std::promise<void>>();
    auto fut = prom->get_future();

    enqueue_([this, prom]() {
        if (rig_ != nullptr)
        {
            disconnectImpl_();
        }
        prom->set_value();
    });

    fut.wait();
    
    waitForAllTasksComplete_();
}

void OmniRigController::connect()
{
    enqueue_(std::bind(&OmniRigController::connectImpl_, this));
}

void OmniRigController::disconnect()
{
    enqueue_(std::bind(&OmniRigController::disconnectImpl_, this));
}

bool OmniRigController::isConnected()
{
    return connected_.load(std::memory_order_acquire);
}

void OmniRigController::ptt(bool state)
{
    enqueue_(std::bind(&OmniRigController::pttImpl_, this, state));
}

void OmniRigController::setFrequency(uint64_t frequency)
{
    noteRequestedFrequency_(frequency);
    enqueue_(std::bind(&OmniRigController::setFrequencyImpl_, this, frequency));
}

void OmniRigController::setMode(IRigFrequencyController::Mode mode, int /*passbandHz*/)
{
    enqueue_(std::bind(&OmniRigController::setModeImpl_, this, mode));
}

void OmniRigController::requestCurrentFrequencyMode()
{
    if (pollQueued_.exchange(true, std::memory_order_acq_rel)) return;
    enqueue_([this]() {
        requestCurrentFrequencyModeImpl_();
        pollQueued_.store(false, std::memory_order_release);
    });
}

int OmniRigController::getRigResponseTimeMicroseconds()
{
    return rigResponseTime_;
}

void OmniRigController::connectImpl_()
{
    // Ensure that COM is properly initialized.
    if (omniRig_) return;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
    {
        onRigError(this, "Could not initialize COM for OmniRig.");
        return;
    }

    // Attempt to create OmniRig COM object.
    auto rv = CoCreateInstance(
        CLSID_OmniRigX,
        NULL,
        CLSCTX_LOCAL_SERVER,
        IID_IOmniRigX,
        (LPVOID*)&omniRig_);
    if (rv == S_OK)
    {
        if (rigId_ == 0)
        {
            omniRig_->get_Rig1(&rig_);
        } 
        else if (rigId_ == 1)
        {
            omniRig_->get_Rig2(&rig_);
        }
        else
        {
            assert(0);
        }

        if (!rig_)
        {
            omniRig_->Release();
            omniRig_ = nullptr;
            CoUninitialize();
            onRigError(this, "OmniRig did not provide the selected rig.");
            return;
        }

        connected_.store(true, std::memory_order_release);
        onRigConnected(this);

        // Anything requested prior to connect is held in currFreq_/currMode_.
        // Save it off as retrieving the radio's current state overwrites both.
        auto pendingFreq = currFreq_;
        auto pendingMode = currMode_;

        frequencyChanged_ = false;
        modeChanged_ = false;
        origFreq_ = 0;
        origMode_ = PM_UNKNOWN;
        currFreq_ = 0;
        currMode_ = UNKNOWN;

        // Get list of writable parameters.
        writableParams_ = 0;
        readableParams_ = 0;
        rig_->get_WriteableParams(&writableParams_);
        rig_->get_ReadableParams(&readableParams_);

        // Get current frequency and mode when we first connect so we can
        // revert on close.
        requestCurrentFrequencyModeImpl_();
        
        // If a freq/mode was set prior to connect, push those changes now.
        // (These do nothing if the radio's already there.)
        if (pendingFreq > 0)
        {
            setFrequencyImpl_(pendingFreq);
        }
        
        if (pendingMode != UNKNOWN)
        {
            setModeImpl_(pendingMode);
        }
    }
    else
    {
        omniRig_ = nullptr;
        CoUninitialize();
        onRigError(this, "Could not create COM object for OmniRig.");
    }
}

void OmniRigController::restoreTuning()
{
    enqueue_([this]() { restoreTuningImpl_(); });
}

void OmniRigController::restoreTuningImpl_()
{
    if (rig_ && restoreOnDisconnect_ && origFreq_ > 0 && (frequencyChanged_ || modeChanged_))
    {
        setFrequencyImpl_(origFreq_);
        
        if (!freqOnly_ && origMode_ != PM_UNKNOWN)
        {
            rig_->put_Mode(origMode_);
        }
    }
    frequencyChanged_ = false;
    modeChanged_ = false;
    origFreq_ = 0;
    requestCurrentFrequencyModeImpl_();
}

void OmniRigController::disconnectImpl_()
{
    if (omniRig_ != nullptr)
    {
        // If we're told to restore on disconnect, do so.
        restoreTuningImpl_();
        
        connected_.store(false, std::memory_order_release);
        rig_->Release();
        omniRig_->Release();
        omniRig_ = nullptr;
        rig_ = nullptr;

        // Only requests made from here on should be pushed on the next connect.
        currFreq_ = 0;
        currMode_ = UNKNOWN;

        onRigDisconnected(this);
        CoUninitialize();
    }
}

void OmniRigController::pttImpl_(bool state)
{
    if (rig_ != nullptr)
    {
        auto oldTime = std::chrono::steady_clock::now();
        rig_->put_Tx(state ? PM_TX : PM_RX);
        auto newTime = std::chrono::steady_clock::now();
        auto totalTimeMicroseconds = (int)std::chrono::duration_cast<std::chrono::microseconds>(newTime - oldTime).count();
        rigResponseTime_ = std::max(rigResponseTime_, totalTimeMicroseconds);
        
        bool changed = false;
        if (pttSet_ != state)
        {
            changed = true;
            onPttChange(this, state);
        }
        
        pttSet_ = state;
        
        if (changed && !state && !destroying_)
        {
            requestCurrentFrequencyMode();
        }
    }
}

void OmniRigController::setFrequencyImpl_(uint64_t frequencyHz)
{
    if (!frequencyHz || frequencyHz > LONG_MAX) return;
    if (!rig_)
    {
        currFreq_ = frequencyHz;
        return;
    }
    if (frequencyHz == currFreq_) return;
    if (pttSet_)
    {
        onRigError(this, "Cannot change radio frequency while transmitting.");
        return;
    }

    const long value = static_cast<long>(frequencyHz);
    const auto writable = [this](RigParamX param) { return !writableParams_ || (writableParams_ & param); };
    RigParamX vfo = PM_UNKNOWN;
    rig_->get_Vfo(&vfo);
    const bool onA = vfo == PM_VFOA || vfo == PM_VFOAA || vfo == PM_VFOAB;
    const bool onB = vfo == PM_VFOB || vfo == PM_VFOBB || vfo == PM_VFOBA;
    HRESULT result = E_FAIL;
    if (onA && writable(PM_FREQA))
        result = rig_->put_FreqA(value);
    else if (onB && writable(PM_FREQB))
        result = rig_->put_FreqB(value);
    if (result != S_OK && writable(PM_FREQ))
        result = rig_->put_Freq(value);
    // A single-VFO rig can publish FREQA without publishing a VFO selector.
    // Do not force a VFO change as a side effect of setting frequency.
    if (result != S_OK && !onA && !onB && (writableParams_ & PM_FREQA) &&
        !(writableParams_ & PM_FREQB))
        result = rig_->put_FreqA(value);
    if (result == S_OK)
    {
        frequencyChanged_ = true;
        std::this_thread::sleep_for(OMNI_RIG_WAIT_TIME);
        if (!destroying_) requestCurrentFrequencyMode();
    }
    else
    {
        std::stringstream error;
        error << "Could not change frequency to " << frequencyHz << " Hz (HRESULT " << result << ')';
        onRigError(this, error.str());
    }
}

void OmniRigController::setModeImpl_(IRigFrequencyController::Mode mode)
{
    if (freqOnly_ || mode == currMode_)
    {
        return;
    }

    RigParamX omniRigMode;

    switch(mode)
    {
        case IRigFrequencyController::USB:
            omniRigMode = PM_SSB_U;
            break;
        case IRigFrequencyController::DIGU:
            omniRigMode = PM_DIG_U;
            break;
        case IRigFrequencyController::LSB:
            omniRigMode = PM_SSB_L;
            break;
        case IRigFrequencyController::DIGL:
            omniRigMode = PM_DIG_L;
            break;
        case IRigFrequencyController::FM:
        case IRigFrequencyController::DIGFM:
            omniRigMode = PM_FM;
            break;
        case IRigFrequencyController::AM:
            omniRigMode = PM_AM;
            break;
        default:
            onRigError(this, "Unknown mode passed into OmniRig.");
            return;
    }

    if (rig_ != nullptr)
    {
        if (pttSet_)
        {
            onRigError(this, "Cannot change radio mode while transmitting.");
            return;
        }
        if (writableParams_ != 0 && !(writableParams_ & omniRigMode))
        {
            onRigError(this, "The selected mode is not writable in this OmniRig rig definition.");
            return;
        }
        auto result = rig_->put_Mode(omniRigMode);
        if (result == S_OK)
        {
            modeChanged_ = true;
            currMode_ = mode;

            // Note: wait required to ensure that change takes effect.
            std::this_thread::sleep_for(OMNI_RIG_WAIT_TIME);

            if (!destroying_)
            {
                requestCurrentFrequencyMode();
            }
        }
        else
        {
            std::stringstream errMsg;
            errMsg << "Could not change mode to " << omniRigMode << " (HRESULT = " << result << ")";
            onRigError(this, errMsg.str());
        }
    }
    else
    {
        currMode_ = mode;
    }
}

void OmniRigController::requestCurrentFrequencyModeImpl_()
{
    RigParamX omniRigMode = PM_UNKNOWN;
    long freq = 0;

    // Note: we ignore attempts to retrieve frequency/mode during
    // TX for several reasons:
    //   a. Some radios do not respond to commands during TX (ex: FT-817)
    //   b. Some radios on their own accord will briefly stop TX to handle the command,
    //      causing distortion of the transmitted signal (ex: Red Pitaya with Thetis).
    if (rig_ != nullptr && !pttSet_)
    {
        RigParamX vfo = PM_UNKNOWN;
        rig_->get_Vfo(&vfo);
        const auto readable = [this](RigParamX param) { return !readableParams_ || (readableParams_ & param); };
        const bool onA = vfo == PM_VFOA || vfo == PM_VFOAA || vfo == PM_VFOAB;
        const bool onB = vfo == PM_VFOB || vfo == PM_VFOBB || vfo == PM_VFOBA;
        HRESULT result = E_FAIL;
        if (onA && readable(PM_FREQA))
            result = rig_->get_FreqA(&freq);
        else if (onB && readable(PM_FREQB))
            result = rig_->get_FreqB(&freq);
        if ((result != S_OK || freq <= 0) && readable(PM_FREQ))
            result = rig_->get_Freq(&freq);
        if ((result != S_OK || freq <= 0) && !onA && !onB &&
            (readableParams_ & PM_FREQA) && !(readableParams_ & PM_FREQB))
            result = rig_->get_FreqA(&freq);
        if (result != S_OK || freq <= 0) return;

        log_info("Got frequency as %ld", freq);
        
        // Mode isn't dependent on VFO in the current OmniRig API (!)        
        rig_->get_Mode(&omniRigMode);

        // Convert OmniRig mode to our mode
        IRigFrequencyController::Mode mode;
        switch (omniRigMode)
        {
            case PM_DIG_U:
                mode = IRigFrequencyController::DIGU;
                break;
            case PM_DIG_L:
                mode = IRigFrequencyController::DIGL;
                break;
            case PM_SSB_U:
                mode = IRigFrequencyController::USB;
                break;
            case PM_SSB_L:
                mode = IRigFrequencyController::LSB;
                break;
            case PM_AM:
                mode = IRigFrequencyController::AM;
                break;
            case PM_FM:
                mode = IRigFrequencyController::FM;
                break;
            default:
                mode = IRigFrequencyController::UNKNOWN;
                break;
        }

        // Publish frequency/mode to subscribers
        currFreq_ = freq;
        currMode_ = mode;
        onFreqModeChange(this, freq, mode);

        if (origFreq_ == 0)
        {
            // Save first freq/mode for restore
            origFreq_ = freq;
            origMode_ = omniRigMode;
        }
    }
}
