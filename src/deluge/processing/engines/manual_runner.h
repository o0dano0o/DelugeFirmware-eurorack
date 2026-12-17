/*
 * Copyright © 2026 The Deluge Firmware contributors
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "processing/engines/manual_engine.h"

/// Glue between the manual trigger view and the CV engine's manual layer. Only does anything while the view is open.
namespace deluge::manual::runner {

Params getSettings();
void loadSettings(const Params& p);
void resetToDefaults();
/// True when the settings differ from the defaults (so a song only stores them when they matter)
bool isCustomised();

ManualEngine& engine();

/// The view came into focus or left it
void open();
void close();
bool isOpen();

/// A pad of gate box `gate` (0 to 3) or of the CV section (x and y 0 to 7)
void gatePad(int32_t gate, int32_t row, bool down);
void cvPad(int32_t x, int32_t y, bool down);

/// Settings, applied to the outputs straight away
void setMode(Mode m);
void setLayout(Layout l);
void setRelease(Release r);
void setRange(uint8_t volts);
void setSlew(uint8_t slew);
void setZoom(int32_t ch, int32_t zoom);
void setGateMode(int32_t gate, GateMode m);

void tick();

} // namespace deluge::manual::runner
