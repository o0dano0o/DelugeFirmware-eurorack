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

#include "processing/engines/manual_runner.h"
#include "gui/ui/ui.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include <cstring>

namespace deluge::manual::runner {

namespace {

ManualEngine manualEngine;
bool open_ = false;
int32_t lastCode_[kNumCV] = {-1, -1};

uint32_t nowMs() {
	return AudioEngine::audioSampleTimer / 44;
}

void currentCodes(int32_t out[kNumCV]) {
	for (int32_t ch = 0; ch < kNumCV; ch++) {
		out[ch] = cvEngine.getLastVoltageCode(ch);
	}
}

/// Hands the engine's state to the CV engine
void push() {
	if (!open_) {
		return;
	}
	cvEngine.setManualGates(manualEngine.gates(), manualEngine.takenGates());
	uint8_t overridden = manualEngine.overrideCV();
	cvEngine.setManualCV(overridden);
	for (int32_t ch = 0; ch < kNumCV; ch++) {
		if (overridden & (1 << ch)) {
			int32_t code = manualEngine.code(ch);
			if (code != lastCode_[ch]) {
				lastCode_[ch] = code;
				cvEngine.sendManualVoltage(static_cast<uint8_t>(ch), static_cast<uint16_t>(code));
			}
		}
		else {
			lastCode_[ch] = -1;
		}
	}
}

void seedIfTaking() {
	if (manualEngine.params().mode == Mode::TAKE) {
		int32_t codes[kNumCV];
		currentCodes(codes);
		manualEngine.seedCV(codes);
	}
}

} // namespace

ManualEngine& engine() {
	return manualEngine;
}

Params getSettings() {
	return manualEngine.params();
}

void loadSettings(const Params& p) {
	manualEngine.setParams(p);
	push();
}

void resetToDefaults() {
	close();
	manualEngine.setParams(Params{});
}

bool isCustomised() {
	Params d;
	const Params& p = manualEngine.params();
	return memcmp(d.gateMode, p.gateMode, sizeof(d.gateMode)) != 0 || p.mode != d.mode || p.layout != d.layout
	       || p.release != d.release || p.rangeVolts != d.rangeVolts || p.slew != d.slew;
}

void open() {
	if (open_) {
		return;
	}
	open_ = true;
	manualEngine.setActive(true);
	lastCode_[0] = lastCode_[1] = -1;
	seedIfTaking();
	push();
}

void close() {
	if (!open_) {
		return;
	}
	manualEngine.setActive(false);
	cvEngine.setManualGates(0, 0);
	cvEngine.setManualCV(0);
	open_ = false;
}

bool isOpen() {
	return open_;
}

void gatePad(int32_t gate, int32_t row, bool down) {
	if (down) {
		manualEngine.gatePress(gate, row, nowMs());
	}
	else {
		manualEngine.gateRelease(gate, nowMs());
	}
	push();
}

void cvPad(int32_t x, int32_t y, bool down) {
	if (down) {
		int32_t codes[kNumCV];
		currentCodes(codes);
		manualEngine.cvPress(x, y, codes, nowMs());
	}
	else {
		manualEngine.cvRelease(x, y, nowMs());
	}
	push();
}

void setMode(Mode m) {
	manualEngine.setMode(m);
	if (open_) {
		cvEngine.setManualCV(0); // let go of the old state before taking over again
		lastCode_[0] = lastCode_[1] = -1;
		seedIfTaking();
		push();
	}
}

void setLayout(Layout l) {
	manualEngine.setLayout(l);
	push();
}

void setRelease(Release r) {
	manualEngine.setRelease(r);
}

void setRange(uint8_t volts) {
	manualEngine.setRange(volts);
}

void setSlew(uint8_t slew) {
	manualEngine.setSlew(slew);
}

void setZoom(int32_t ch, int32_t zoom) {
	manualEngine.setZoom(ch, zoom);
}

void setGateMode(int32_t gate, GateMode m) {
	manualEngine.setGateMode(gate, m);
	push();
}

void tick() {
	if (!open_) {
		return;
	}
	UI* ui = getCurrentUI();
	if (!ui || ui->getUIType() != UIType::MANUAL) {
		close(); // left the view some other way
		return;
	}
	manualEngine.tick(nowMs());
	push();
}

} // namespace deluge::manual::runner
