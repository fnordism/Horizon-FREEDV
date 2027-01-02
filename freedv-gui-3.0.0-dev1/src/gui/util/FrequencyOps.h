//==========================================================================
// Name:            FrequencyOps.h
// Purpose:         Common code to handle frequency/mode related operations.
// Created:         May 13, 2026
// Authors:         Mooneer Salem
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

#ifndef FREQUENCY_OPS_H
#define FREQUENCY_OPS_H

#include <cstring>
#include <cctype>
#include <string>
#include <string_view>
#include "../../NeuralModem.h"
#include "../../rig_control/HamlibRigController.h"
#include "../dialogs/filter_frequency.h"

inline constexpr uint64_t EscherMinimumFrequencyHz = 25000000;

inline bool IsEscherRadioModeValid(uint64_t frequency, IRigFrequencyController::Mode mode)
{
    return frequency >= EscherMinimumFrequencyHz &&
        (mode == IRigFrequencyController::FM || mode == IRigFrequencyController::DIGFM);
}

// Reporter labels and wire IDs differ for some modems.
inline std::string NormalizeReporterModem(std::string_view label)
{
    std::string mode;
    for (unsigned char ch : label)
        if (ch != ' ' && ch != '-' && ch != '_')
            mode += static_cast<char>(std::toupper(ch));
    if (mode == "NORA" || mode == "NORA1") return NeuralModem::NoraV1;
    if (mode == "NORA2") return NeuralModem::NoraV2;
    if (mode == "MONDRIAN1" || mode == "MONDRIANV1") return NeuralModem::Mondrian;
    if (mode == "PACE" || mode == "PACE1") return NeuralModem::PaceV1;
    if (mode == "ESCHER" || mode == "ESCHERV1") return NeuralModem::Escher;
    if (mode == "RADEV2(NBEETV)") return "NBEETV";
    return mode;
}

// RADEV2, NORA, Mondrian and PACE use upper sideband for digital operation on every band.
inline bool UsesUpperSidebandOnEveryBand(const char* modem)
{
    return std::strcmp(modem, "RADEV2") == 0 ||
        (NeuralModem::isMode(modem) && std::strcmp(modem, NeuralModem::Escher) != 0);
}

inline HamlibRigController::Mode GetModeForFrequency(
    uint64_t frequency, bool useAnalogModes, bool inAnalog, bool upperSideband, bool fmModem = false)
{
    if (!inAnalog)
    {
        if (fmModem) return HamlibRigController::FM;
        if (upperSideband)
            return useAnalogModes ? HamlibRigController::USB : HamlibRigController::DIGU;

        const auto band = GetFilterForFrequency(frequency);
        const bool lowerSideband = band == BAND_160M || band == BAND_80M || band == BAND_40M;
        if (useAnalogModes)
            return lowerSideband ? HamlibRigController::LSB : HamlibRigController::USB;
        return lowerSideband ? HamlibRigController::DIGL : HamlibRigController::DIGU;
    }

    // Widest 60 meter allocation is 5.250-5.450 MHz per https://en.wikipedia.org/wiki/60-meter_band.
    bool is60MeterBand = 
        frequency >= 5250000 && 
        frequency <= 5450000;
    
    HamlibRigController::Mode lsbMode = HamlibRigController::LSB;
    HamlibRigController::Mode usbMode = HamlibRigController::USB;
    
    HamlibRigController::Mode newMode;
    if (frequency < 10000000 &&
        !is60MeterBand)
    {
        newMode = lsbMode;
    }
    else
    {
        newMode = usbMode;
    }

    return newMode;
}

#endif // FREQUENCY_OPS_H