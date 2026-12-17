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

#include "processing/engines/manual_engine.h"
#include <algorithm>

namespace deluge::manual {

namespace {
constexpr int32_t kCodesPerVolt = 6552;
constexpr uint32_t kReleaseGraceMs = 30; ///< sliding a finger releases one pad just before pressing the next
constexpr uint32_t kFineDelayMs = 60;    ///< a second finger only counts as "fine" once it has stayed down this long
constexpr int32_t kRatchetHz[kNumRates] = {2, 3, 5, 7, 10, 14, 20, 30};
constexpr int32_t kSlewMs[4] = {0, 40, 150, 600};

bool reached(uint32_t now, uint32_t when) {
	return static_cast<int32_t>(now - when) >= 0;
}
} // namespace

int32_t ManualEngine::ratchetHz(int32_t row) {
	return kRatchetHz[std::clamp<int32_t>(row, 0, kNumRates - 1)];
}

int32_t ManualEngine::slewMs(int32_t slew) {
	return kSlewMs[std::clamp<int32_t>(slew, 0, 3)];
}

int32_t ManualEngine::codeForFrac(int32_t frac) const {
	frac = std::clamp<int32_t>(frac, 0, kMaxFrac);
	return frac * (kCodesPerVolt * params_.rangeVolts) / kMaxFrac;
}

int32_t ManualEngine::fracForCode(int32_t code) const {
	int32_t full = kCodesPerVolt * params_.rangeVolts;
	return std::clamp<int32_t>(code, 0, full) * kMaxFrac / full;
}

void ManualEngine::clearGate(int32_t g) {
	held_[g] = 0;
	latched_[g] = false;
	pulsing_[g] = false;
}

void ManualEngine::clearTouches() {
	for (int32_t ch = 0; ch < kNumCV; ch++) {
		numTouches_[ch] = 0;
		releasing_[ch] = false;
	}
}

void ManualEngine::setParams(const Params& p) {
	params_ = p;
	params_.rangeVolts = p.rangeVolts == 5 ? 5 : 10;
	params_.slew = std::min<uint8_t>(p.slew, 3);
	for (int32_t g = 0; g < kNumGates; g++) {
		clearGate(g);
	}
	clearTouches();
	override_ = 0;
	gateMask_ = 0;
}

void ManualEngine::setGateMode(int32_t gate, GateMode m) {
	if (gate < 0 || gate >= kNumGates) {
		return;
	}
	params_.gateMode[gate] = m;
	clearGate(gate);
	refreshGates(lastMs_);
}

void ManualEngine::setMode(Mode m) {
	if (m == params_.mode) {
		return;
	}
	params_.mode = m;
	clearTouches();
	override_ = 0; // the runner seeds take mode again from the real outputs
}

void ManualEngine::setLayout(Layout l) {
	params_.layout = l;
	clearTouches();
	if (params_.mode == Mode::OVERLAY) {
		override_ = 0;
	}
}

void ManualEngine::setRelease(Release r) {
	params_.release = r;
}

void ManualEngine::setRange(uint8_t volts) {
	int32_t oldCode[kNumCV] = {cur_[0], cur_[1]};
	params_.rangeVolts = volts == 5 ? 5 : 10;
	// keep the same voltage where possible: the fraction follows the new range
	for (int32_t ch = 0; ch < kNumCV; ch++) {
		frac_[ch] = fracForCode(oldCode[ch]);
	}
}

void ManualEngine::setSlew(uint8_t slew) {
	params_.slew = std::min<uint8_t>(slew, 3);
}

void ManualEngine::setZoom(int32_t ch, int32_t zoom) {
	if (ch < 0 || ch >= kNumCV) {
		return;
	}
	zoom_[ch] = std::clamp<int32_t>(zoom, 0, kMaxZoom);
	int32_t w = windowSize(ch);
	lo_[ch] = std::clamp<int32_t>(frac_[ch] - w / 2, 0, kMaxFrac - w);
}

void ManualEngine::setActive(bool active) {
	if (active == active_) {
		return;
	}
	active_ = active;
	if (!active) {
		for (int32_t g = 0; g < kNumGates; g++) {
			clearGate(g);
		}
		clearTouches();
		override_ = 0;
		gateMask_ = 0;
	}
}

void ManualEngine::refreshGates(uint32_t nowMs) {
	uint8_t mask = 0;
	for (int32_t g = 0; g < kNumGates; g++) {
		bool high = false;
		switch (params_.gateMode[g]) {
		case GateMode::MOMENTARY:
			high = held_[g] > 0;
			break;
		case GateMode::TOGGLE:
			high = latched_[g];
			break;
		default: // trigger and ratchet are pulses
			high = pulsing_[g] && !reached(nowMs, pulseUntil_[g]);
			break;
		}
		if (high) {
			mask |= 1 << g;
		}
	}
	gateMask_ = mask;
}

void ManualEngine::gatePress(int32_t gate, int32_t row, uint32_t nowMs) {
	if (!active_ || gate < 0 || gate >= kNumGates) {
		return;
	}
	lastMs_ = nowMs;
	held_[gate]++;
	switch (params_.gateMode[gate]) {
	case GateMode::TOGGLE:
		latched_[gate] = !latched_[gate];
		break;
	case GateMode::TRIGGER:
		pulsing_[gate] = true;
		pulseUntil_[gate] = nowMs + params_.trigMs;
		break;
	case GateMode::RATCHET: {
		int32_t hz = ratchetHz(row);
		bool first = held_[gate] == 1;
		rateRow_[gate] = row;
		if (first) {
			pulsing_[gate] = true;
			pulseUntil_[gate] = nowMs + std::min<int32_t>(params_.trigMs, 500 / hz);
			nextRatchet_[gate] = nowMs + 1000 / hz;
		}
		break;
	}
	default:
		break;
	}
	refreshGates(nowMs);
}

void ManualEngine::gateRelease(int32_t gate, uint32_t nowMs) {
	if (gate < 0 || gate >= kNumGates || held_[gate] <= 0) {
		return;
	}
	lastMs_ = nowMs;
	held_[gate]--;
	refreshGates(nowMs);
}

/// The value of an axis from the pads held on it: the first is the coarse value, a later one that has stayed down
/// adds a small offset, plus or minus an eighth of the window
void ManualEngine::recompute(int32_t ch, uint32_t nowMs) {
	int32_t n = numTouches_[ch];
	if (n == 0) {
		return;
	}
	int32_t value = touchFrac_[ch][0];
	if (n >= 2 && reached(nowMs, touchAt_[ch][n - 1] + kFineDelayMs)) {
		int32_t w = windowSize(ch);
		int32_t offset = (touchFrac_[ch][n - 1] - (lo_[ch] + w / 2)) / 4;
		value += offset;
	}
	frac_[ch] = std::clamp<int32_t>(value, 0, kMaxFrac);
	if (params_.slew == 0) {
		cur_[ch] = codeForFrac(frac_[ch]);
	}
}

void ManualEngine::touchChannel(int32_t ch, int32_t id, int32_t frac, const int32_t currentCode[kNumCV],
                                uint32_t nowMs) {
	bool starting = !(override_ & (1 << ch));
	if (starting) {
		cur_[ch] = currentCode[ch];
		override_ |= 1 << ch;
	}
	int32_t n = numTouches_[ch];
	if (n >= kMaxFingers) {
		n = kMaxFingers - 1; // too many fingers: the newest replaces the last
	}
	touchId_[ch][n] = id;
	touchFrac_[ch][n] = std::clamp<int32_t>(frac, 0, kMaxFrac);
	touchAt_[ch][n] = nowMs;
	numTouches_[ch] = n + 1;
	releasing_[ch] = false;
	recompute(ch, nowMs);
}

void ManualEngine::cvPress(int32_t x, int32_t y, const int32_t currentCode[kNumCV], uint32_t nowMs) {
	if (!active_ || x < 0 || x >= kPadSize || y < 0 || y >= kPadSize) {
		return;
	}
	lastMs_ = nowMs;
	int32_t id = x * kPadSize + y;
	if (params_.layout == Layout::XY) {
		touchChannel(0, id, lo_[0] + x * windowSize(0) / (kPadSize - 1), currentCode, nowMs);
		touchChannel(1, id, lo_[1] + y * windowSize(1) / (kPadSize - 1), currentCode, nowMs);
	}
	else {
		int32_t ch = x / 4;
		int32_t step = y * 4 + (x % 4); // 0..31
		touchChannel(ch, id, lo_[ch] + step * windowSize(ch) / 31, currentCode, nowMs);
	}
}

void ManualEngine::releaseChannel(int32_t ch, int32_t id, uint32_t nowMs) {
	int32_t n = numTouches_[ch];
	for (int32_t i = 0; i < n; i++) {
		if (touchId_[ch][i] == id) {
			for (int32_t j = i; j + 1 < n; j++) {
				touchId_[ch][j] = touchId_[ch][j + 1];
				touchFrac_[ch][j] = touchFrac_[ch][j + 1];
				touchAt_[ch][j] = touchAt_[ch][j + 1];
			}
			numTouches_[ch] = --n;
			break;
		}
	}
	if (n == 0) {
		releasing_[ch] = true;
		releaseAt_[ch] = nowMs + kReleaseGraceMs;
	}
	else {
		recompute(ch, nowMs);
	}
}

void ManualEngine::cvRelease(int32_t x, int32_t y, uint32_t nowMs) {
	if (x < 0 || x >= kPadSize || y < 0 || y >= kPadSize) {
		return;
	}
	lastMs_ = nowMs;
	int32_t id = x * kPadSize + y;
	if (params_.layout == Layout::XY) {
		releaseChannel(0, id, nowMs);
		releaseChannel(1, id, nowMs);
	}
	else {
		releaseChannel(x / 4, id, nowMs);
	}
}

void ManualEngine::seedCV(const int32_t currentCode[kNumCV]) {
	if (!active_ || params_.mode != Mode::TAKE) {
		return;
	}
	for (int32_t ch = 0; ch < kNumCV; ch++) {
		if (!(override_ & (1 << ch))) {
			cur_[ch] = currentCode[ch];
			frac_[ch] = fracForCode(currentCode[ch]);
			override_ |= 1 << ch;
		}
	}
}

void ManualEngine::tick(uint32_t nowMs) {
	uint32_t dt = std::min<uint32_t>(nowMs - lastMs_, 1000);
	lastMs_ = nowMs;
	if (!active_) {
		return;
	}
	for (int32_t g = 0; g < kNumGates; g++) {
		if (params_.gateMode[g] == GateMode::RATCHET && held_[g] > 0 && reached(nowMs, nextRatchet_[g])) {
			int32_t hz = ratchetHz(rateRow_[g]);
			pulsing_[g] = true;
			pulseUntil_[g] = nowMs + std::min<int32_t>(params_.trigMs, 500 / hz);
			nextRatchet_[g] += 1000 / hz;
			if (reached(nowMs, nextRatchet_[g])) {
				nextRatchet_[g] = nowMs + 1000 / hz; // fell behind after a pause
			}
		}
	}
	refreshGates(nowMs);

	for (int32_t ch = 0; ch < kNumCV; ch++) {
		if (numTouches_[ch] >= 2) {
			recompute(ch, nowMs); // a second finger starts to count as fine after a moment
		}
		if (releasing_[ch] && reached(nowMs, releaseAt_[ch])) {
			releasing_[ch] = false;
			if (params_.mode == Mode::OVERLAY) {
				override_ &= ~(1 << ch); // back to whatever drives it
				continue;
			}
			if (params_.release == Release::RETURN) {
				frac_[ch] = 0;
			}
		}
		if (!(override_ & (1 << ch))) {
			continue;
		}
		int32_t target = codeForFrac(frac_[ch]);
		int32_t tau = slewMs(params_.slew);
		if (tau == 0) {
			cur_[ch] = target;
			continue;
		}
		if (dt == 0) {
			continue;
		}
		int32_t diff = target - cur_[ch];
		if (diff == 0) {
			continue;
		}
		int32_t step = static_cast<int32_t>(static_cast<int64_t>(diff) * std::min<int32_t>(static_cast<int32_t>(dt), tau) / tau);
		if (step == 0) {
			step = diff > 0 ? 1 : -1;
		}
		cur_[ch] += step;
		if ((diff > 0 && cur_[ch] > target) || (diff < 0 && cur_[ch] < target)) {
			cur_[ch] = target;
		}
	}
}

} // namespace deluge::manual
