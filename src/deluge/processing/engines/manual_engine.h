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

#include <cstdint>

/// Manual gate and CV control: four gate boxes and a CV section you play by hand. Pure logic (no hardware): the runner
/// feeds it pad events and the time, and reads back which gates are high and what the CV outputs should be.
namespace deluge::manual {

constexpr int32_t kNumGates = 4;
constexpr int32_t kNumCV = 2;
constexpr int32_t kNumRates = 8; ///< ratchet rates: one per row of a gate box
constexpr int32_t kPadSize = 8;  ///< the CV section is 8 x 8 pads
constexpr int32_t kMaxFrac = 1000;
constexpr int32_t kMaxFingers = 4; ///< pads held at once on one CV axis

enum class GateMode : uint8_t { MOMENTARY, TRIGGER, TOGGLE, RATCHET };
/// Overlay: gates add to whatever else drives them and a CV is only overridden while touched.
/// Take: the manual layer is the only thing driving the four gates, and the CVs stay where you left them.
enum class Mode : uint8_t { OVERLAY, TAKE };
enum class Layout : uint8_t { XY, FADERS };
/// Take mode, after letting go of a CV pad: stay at that value, or spring back to 0 V
enum class Release : uint8_t { HOLD, RETURN };

struct Params {
	GateMode gateMode[kNumGates] = {GateMode::MOMENTARY, GateMode::TRIGGER, GateMode::TOGGLE, GateMode::RATCHET};
	Mode mode = Mode::OVERLAY;
	Layout layout = Layout::XY;
	Release release = Release::HOLD;
	uint8_t rangeVolts = 10; ///< 5 or 10: the voltage of the top of the pad
	uint8_t slew = 0;        ///< 0 off, 1 to 3 increasingly slow glide
	uint8_t trigMs = 15;
};

class ManualEngine {
public:
	const Params& params() const { return params_; }
	void setParams(const Params& p);
	void setGateMode(int32_t gate, GateMode m);
	void setMode(Mode m);
	void setLayout(Layout l);
	void setRelease(Release r);
	void setRange(uint8_t volts);
	void setSlew(uint8_t slew);

	/// Zoom of a CV axis: 0 is the whole range, each step doubles the detail (up to 3). Zooming in centres the pad on
	/// the current value.
	static constexpr int32_t kMaxZoom = 3;
	void setZoom(int32_t ch, int32_t zoom);
	int32_t zoom(int32_t ch) const { return zoom_[ch]; }
	/// The part of the range the pad covers, as fractions (0..kMaxFrac)
	int32_t windowLo(int32_t ch) const { return lo_[ch]; }
	int32_t windowSize(int32_t ch) const { return kMaxFrac >> zoom_[ch]; }

	/// Switched on while the view is open. Switching off lets go of everything
	void setActive(bool active);
	bool active() const { return active_; }

	/// Ratchet rate (Hz) for a row of a gate box
	static int32_t ratchetHz(int32_t row);
	/// Length in ms of the glide for a slew setting (0 = none)
	static int32_t slewMs(int32_t slew);
	/// The DAC code for a fraction (0..kMaxFrac) of the range
	int32_t codeForFrac(int32_t frac) const;
	int32_t fracForCode(int32_t code) const;

	/// A pad of gate box `gate` went down or up; `row` is 0 (bottom) to 7
	void gatePress(int32_t gate, int32_t row, uint32_t nowMs);
	void gateRelease(int32_t gate, uint32_t nowMs);

	/// A pad of the CV section (x and y 0 to 7, y 0 at the bottom). `currentCode(ch)` is what the output has now, which
	/// the glide starts from.
	///
	/// Several pads can be held on one axis: the first sets the value (coarse) and the one pressed last adds a small
	/// offset on top (fine, plus or minus an eighth of the visible window around the middle of the window). Letting
	/// go of the fine finger springs back to the coarse value.
	void cvPress(int32_t x, int32_t y, const int32_t currentCode[kNumCV], uint32_t nowMs);
	void cvRelease(int32_t x, int32_t y, uint32_t nowMs);
	/// In take mode with nothing overriding yet: pick up where the output is, so holding keeps the sound
	void seedCV(const int32_t currentCode[kNumCV]);

	/// Moves time on: pulse ends, ratchets, glide, delayed releases
	void tick(uint32_t nowMs);

	uint8_t gates() const { return gateMask_; }
	/// Gates whose other drivers are silenced (all four in take mode while active)
	uint8_t takenGates() const { return (active_ && params_.mode == Mode::TAKE) ? 0xF : 0; }
	/// CV channels the manual layer is driving, and the code each should output
	uint8_t overrideCV() const { return override_; }
	int32_t code(int32_t ch) const { return cur_[ch]; }
	/// For displays
	int32_t targetFrac(int32_t ch) const { return frac_[ch]; }
	bool toggleOn(int32_t gate) const { return latched_[gate]; }
	int32_t heldCount(int32_t gate) const { return held_[gate]; }

private:
	void refreshGates(uint32_t nowMs);
	void touchChannel(int32_t ch, int32_t id, int32_t frac, const int32_t currentCode[kNumCV], uint32_t nowMs);
	void releaseChannel(int32_t ch, int32_t id, uint32_t nowMs);
	void recompute(int32_t ch, uint32_t nowMs);
	void clearGate(int32_t g);
	void clearTouches();

	Params params_;
	bool active_ = false;
	uint32_t lastMs_ = 0;
	uint8_t gateMask_ = 0;
	int32_t held_[kNumGates] = {};
	bool latched_[kNumGates] = {};
	int32_t rateRow_[kNumGates] = {};
	uint32_t pulseUntil_[kNumGates] = {};
	bool pulsing_[kNumGates] = {};
	uint32_t nextRatchet_[kNumGates] = {};

	int32_t zoom_[kNumCV] = {};
	int32_t lo_[kNumCV] = {};
	uint8_t override_ = 0;
	int32_t cur_[kNumCV] = {};
	int32_t frac_[kNumCV] = {};
	/// Pads held on each axis, oldest first
	int32_t numTouches_[kNumCV] = {};
	int32_t touchId_[kNumCV][kMaxFingers] = {};
	int32_t touchFrac_[kNumCV][kMaxFingers] = {};
	uint32_t touchAt_[kNumCV][kMaxFingers] = {};
	bool releasing_[kNumCV] = {};
	uint32_t releaseAt_[kNumCV] = {};
};

} // namespace deluge::manual
