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

#include "gui/views/manual_view.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/eurorack_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "processing/engines/manual_runner.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace deluge;
using namespace gui;
using namespace deluge::manual;

ManualView manualView{};

namespace {

constexpr int32_t kPopupMs = 800;
const RGB kGateColours[kNumGates] = {{255, 90, 40}, {240, 200, 40}, {60, 220, 100}, {80, 140, 255}};
const RGB kCVColours[kNumCV] = {{255, 140, 40}, {60, 200, 230}};
const RGB kPadBase{14, 14, 40};
const RGB kCursorColour{255, 255, 255};
const RGB kSwitchColour{225, 185, 105};
const RGB kTakeColour{255, 60, 60};
const RGB kModeColours[4] = {{230, 230, 230}, {240, 200, 40}, {60, 220, 100}, {230, 70, 230}};

constexpr int32_t kRowMode = 7;
constexpr int32_t kRowLayout = 6;
constexpr int32_t kRowRelease = 5;
constexpr int32_t kRowRange = 4;
constexpr int32_t kRowSlew = 3;
constexpr int32_t kRowZoom1 = 2; ///< zoom of CV 1 (press to reset)
constexpr int32_t kRowZoom2 = 1;

RGB scaled(RGB c, int32_t pct) {
	return c.transform([pct](uint8_t v) { return static_cast<uint8_t>(v * pct / 100); });
}

char const* gateModeName(GateMode m, bool oled) {
	switch (m) {
	case GateMode::MOMENTARY:
		return oled ? "momentary" : "MOM";
	case GateMode::TRIGGER:
		return oled ? "trigger" : "TRIG";
	case GateMode::TOGGLE:
		return oled ? "toggle" : "TOGL";
	default:
		return oled ? "ratchet" : "rAtC";
	}
}

} // namespace

bool ManualView::opened() {
	focusRegained();
	return true;
}

void ManualView::focusRegained() {
	ClipView::focusRegained();

	indicator_leds::setLedState(IndicatorLED::SAVE, false);
	indicator_leds::setLedState(IndicatorLED::LOAD, false);
	indicator_leds::setLedState(IndicatorLED::BACK, false);

	Clip* clip = getCurrentClip();
	if (clip) {
		view.focusRegained();
		view.setActiveModControllableTimelineCounter(clip);
	}
	PadLEDs::clearTickSquares();
	lastSignature_ = 0xFFFFFFFF;
	runner::open();

	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		display->setScrollingText("MANUAL");
	}
	uiNeedsRendering(this);
}

void ManualView::graphicsRoutine() {
	const ManualEngine& e = runner::engine();
	uint32_t signature = e.gates();
	signature = signature * 31 + e.overrideCV();
	signature = signature * 1031 + static_cast<uint32_t>(e.targetFrac(0));
	signature = signature * 1031 + static_cast<uint32_t>(e.targetFrac(1));
	signature = signature * 7 + static_cast<uint32_t>(e.zoom(0)) * 4 + static_cast<uint32_t>(e.zoom(1));
	signature = signature * 1031 + static_cast<uint32_t>(e.windowLo(0)) + 7 * static_cast<uint32_t>(e.windowLo(1));
	const Params& p = e.params();
	signature = signature * 31 + static_cast<uint32_t>(p.mode) + 3 * static_cast<uint32_t>(p.layout)
	            + 7 * static_cast<uint32_t>(p.release) + 11 * p.slew + (p.rangeVolts == 5 ? 13 : 0);
	for (int32_t g = 0; g < kNumGates; g++) {
		signature = signature * 5 + static_cast<uint32_t>(p.gateMode[g]) + (e.toggleOn(g) ? 17 : 0)
		            + (e.heldCount(g) ? 19 : 0);
	}
	if (signature != lastSignature_) {
		lastSignature_ = signature;
		uiNeedsRendering(this);
	}
}

bool ManualView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	if (!image) {
		return true;
	}
	PadLEDs::renderingLock = true;

	const ManualEngine& e = runner::engine();
	const Params& p = e.params();
	// where the cursor sits in the pad, and how far the faders are filled
	auto position = [&e](int32_t ch, int32_t count) {
		int32_t w = e.windowSize(ch);
		int32_t pos = ((e.targetFrac(ch) - e.windowLo(ch)) * (count - 1) + w / 2) / w;
		return std::clamp<int32_t>(pos, 0, count - 1);
	};
	int32_t cx = position(0, kPadSize);
	int32_t cy = position(1, kPadSize);
	int32_t steps[kNumCV] = {position(0, 32), position(1, 32)};
	bool taking = p.mode == Mode::TAKE;

	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (!(whichRows & (1 << y))) {
			continue;
		}
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			RGB c = colours::black;
			if (x < 8) {
				int32_t g = x / 2;
				bool high = e.gates() & (1 << g);
				// ratchet boxes show their rate by row
				int32_t idle = p.gateMode[g] == GateMode::RATCHET ? 8 + y * 5 : 14;
				c = high ? kGateColours[g] : scaled(kGateColours[g], idle);
			}
			else {
				int32_t px = x - 8;
				if (p.layout == Layout::XY) {
					c = kPadBase;
					if (px == cx || y == cy) {
						c = scaled(kCVColours[px == cx ? 0 : 1], (e.overrideCV() || taking) ? 45 : 18);
					}
					if (px == cx && y == cy) {
						c = (e.overrideCV() || taking) ? kCursorColour : scaled(kCursorColour, 25);
					}
				}
				else {
					int32_t ch = px / 4;
					int32_t step = y * 4 + (px % 4);
					bool live = e.overrideCV() & (1 << ch);
					c = kPadBase;
					if (step <= steps[ch]) {
						c = scaled(kCVColours[ch], live || taking ? 70 : 25);
					}
					if (step == steps[ch]) {
						c = live || taking ? kCursorColour : scaled(kCursorColour, 25);
					}
				}
			}
			image[y][x] = c;
		}
		if (occupancyMask) {
			memset(occupancyMask[y], 64, kDisplayWidth);
		}
	}

	PadLEDs::renderingLock = false;
	return true;
}

bool ManualView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                               uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}
	const Params& p = runner::engine().params();
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (!(whichRows & (1 << y))) {
			continue;
		}
		RGB c = colours::black;
		if (y == kRowMode) {
			c = p.mode == Mode::TAKE ? kTakeColour : scaled(kSwitchColour, 40);
		}
		else if (y == kRowLayout) {
			c = p.layout == Layout::FADERS ? kSwitchColour : scaled(kSwitchColour, 12);
		}
		else if (y == kRowRelease) {
			int32_t pct = p.release == Release::RETURN ? 100 : 12;
			c = scaled(kSwitchColour, p.mode == Mode::TAKE ? pct : pct / 3);
		}
		else if (y == kRowRange) {
			c = p.rangeVolts == 10 ? kSwitchColour : scaled(kSwitchColour, 12);
		}
		else if (y == kRowSlew) {
			c = scaled(kSwitchColour, p.slew == 0 ? 6 : 25 * p.slew + 25);
		}
		else if (y == kRowZoom1 || y == kRowZoom2) {
			int32_t z = runner::engine().zoom(y == kRowZoom1 ? 0 : 1);
			c = scaled(kCVColours[y == kRowZoom1 ? 0 : 1], z == 0 ? 8 : 25 * z + 25);
		}
		image[y][kDisplayWidth] = c;
		if (kSideBarWidth > 1) {
			RGB g = colours::black;
			int32_t gate = kDisplayHeight - 1 - y;
			if (gate >= 0 && gate < kNumGates) {
				g = kModeColours[static_cast<int32_t>(p.gateMode[gate])];
				g = scaled(g, runner::engine().gates() & (1 << gate) ? 100 : 25);
			}
			image[y][kDisplayWidth + 1] = g;
		}
		if (occupancyMask) {
			memset(occupancyMask[y] + kDisplayWidth, 0, kSideBarWidth);
		}
	}
	return true;
}

void ManualView::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
#if OLED_MAIN_HEIGHT_PIXELS == 64
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 6;
#else
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 1;
#endif
	canvas.drawStringCentred("Manual", yPos, kTextSpacingX, kTextSpacingY);
	yPos += 12;
	const Params& p = runner::engine().params();
	char text[64];
	snprintf(text, sizeof(text), "%s  %s  %dV%s", p.mode == Mode::TAKE ? "Take" : "Overlay",
	         p.layout == Layout::XY ? "XY" : "Faders", static_cast<int>(p.rangeVolts), p.slew ? "  Slew" : "");
	canvas.drawStringCentred(text, yPos, kTextSpacingX, kTextSpacingY);
}

void ManualView::refreshOLED() {
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	uiNeedsRendering(this);
}

void ManualView::showValuePopup(char const* text) {
	if (display->haveOLED()) {
		display->popupTextTemporary(text);
	}
	else {
		display->displayPopup(text, 0, true);
		uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kPopupMs);
	}
}

void ManualView::showNamePopup(char const* text) {
	if (display->haveOLED()) {
		display->popupTextTemporary(text);
	}
	else {
		display->setScrollingText(text);
	}
}

ActionResult ManualView::timerCallback() {
	display->cancelPopup();
	return ActionResult::DEALT_WITH;
}

void ManualView::showSlew() {
	static char const* const names7[4] = {"OFF", "S1", "S2", "S3"};
	static char const* const namesOled[4] = {"Slew off", "Slew short", "Slew medium", "Slew long"};
	int32_t s = runner::engine().params().slew;
	showValuePopup(display->haveOLED() ? namesOled[s] : names7[s]);
}

void ManualView::showZoom(int32_t ch) {
	char text[24];
	int32_t z = 1 << runner::engine().zoom(ch);
	if (display->haveOLED()) {
		snprintf(text, sizeof(text), "CV %d zoom %dx", static_cast<int>(ch + 1), static_cast<int>(z));
	}
	else {
		snprintf(text, sizeof(text), "%dx%d", static_cast<int>(ch + 1), static_cast<int>(z));
	}
	showValuePopup(text);
}

void ManualView::zoomBy(int32_t ch, int32_t offset) {
	runner::setZoom(ch, runner::engine().zoom(ch) + (offset > 0 ? 1 : -1));
	showZoom(ch);
	refreshOLED();
}

void ManualView::selectEncoderAction(int8_t offset) {
	int32_t s = (runner::engine().params().slew + (offset > 0 ? 1 : 3)) % 4;
	runner::setSlew(static_cast<uint8_t>(s));
	showSlew();
	refreshOLED();
}

ActionResult ManualView::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	if (b == BACK) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			display->cancelPopup();
			runner::close();
			changeRootUI(eurorackView.takeBackTarget(&eurorackView));
		}
		return ActionResult::DEALT_WITH;
	}
	return ClipView::buttonAction(b, on, inCardRoutine);
}

ActionResult ManualView::padAction(int32_t x, int32_t y, int32_t velocity) {
	if (x < kDisplayWidth) {
		if (x < 8) {
			runner::gatePad(x / 2, y, velocity != 0);
		}
		else {
			runner::cvPad(x - 8, y, velocity != 0);
		}
		uiNeedsRendering(this);
		return ActionResult::DEALT_WITH;
	}

	// right sidebar: the mode of each gate
	if (x == kDisplayWidth + 1) {
		int32_t gate = kDisplayHeight - 1 - y;
		if (velocity && gate >= 0 && gate < kNumGates) {
			int32_t m = (static_cast<int32_t>(runner::engine().params().gateMode[gate]) + 1) % 4;
			runner::setGateMode(gate, static_cast<GateMode>(m));
			char text[40];
			if (display->haveOLED()) {
				snprintf(text, sizeof(text), "Gate %d: %s", static_cast<int>(gate + 1),
				         gateModeName(static_cast<GateMode>(m), true));
			}
			else {
				snprintf(text, sizeof(text), "%s", gateModeName(static_cast<GateMode>(m), false));
			}
			showValuePopup(text);
			refreshOLED();
		}
		return ActionResult::DEALT_WITH;
	}

	// left sidebar: only presses count
	if (!velocity) {
		return ActionResult::DEALT_WITH;
	}
	const Params& p = runner::engine().params();
	bool oled = display->haveOLED();
	if (y == kRowMode) {
		runner::setMode(p.mode == Mode::TAKE ? Mode::OVERLAY : Mode::TAKE);
		showNamePopup(p.mode == Mode::TAKE ? (oled ? "Take: only you drive the gates" : "TAKE") : (oled ? "Overlay" : "OVER"));
	}
	else if (y == kRowLayout) {
		runner::setLayout(p.layout == Layout::XY ? Layout::FADERS : Layout::XY);
		showNamePopup(p.layout == Layout::XY ? (oled ? "XY pad" : "xy") : (oled ? "Faders" : "FAdE"));
	}
	else if (y == kRowRelease) {
		runner::setRelease(p.release == Release::HOLD ? Release::RETURN : Release::HOLD);
		showNamePopup(p.release == Release::HOLD ? (oled ? "CV holds" : "HOLd") : (oled ? "CV returns to 0 V" : "rtrn"));
	}
	else if (y == kRowRange) {
		runner::setRange(p.rangeVolts == 10 ? 5 : 10);
		showNamePopup(p.rangeVolts == 10 ? (oled ? "Range 10 V" : "10V") : (oled ? "Range 5 V" : "5V"));
	}
	else if (y == kRowZoom1 || y == kRowZoom2) {
		runner::setZoom(y == kRowZoom1 ? 0 : 1, 0);
		showZoom(y == kRowZoom1 ? 0 : 1);
	}
	else if (y == kRowSlew) {
		runner::setSlew(static_cast<uint8_t>((p.slew + 1) % 4));
		showSlew();
	}
	refreshOLED();
	return ActionResult::DEALT_WITH;
}
