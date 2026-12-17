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

#include "definitions_cxx.hpp"
#include "gui/views/clip_view.h"
#include "hid/button.h"

/// Manual trigger view: four gate boxes and a CV section to play the Eurorack outputs by hand.
///
/// Main grid, left half: four gate boxes, each two pads wide and the full height. Touch anywhere in a box to play that
///   gate. Each box has its own mode (right sidebar, top four pads): momentary (high while held), trigger (short
///   pulse), toggle (tap on, tap off) or ratchet (repeats while held, faster the higher up the box you touch).
/// Main grid, right half: the CV section. Either an XY pad (left to right is CV 1, bottom to top is CV 2) or two
///   faders (four pads wide each, rising row by row). Hold one pad and touch a second one on the same axis to add a
///   fine offset on top of the first (the first sets the value, the second nudges it).
/// Left sidebar from the top: overlay / take, XY / faders, hold / return (take mode), 5 V / 10 V, slew, then the zoom
///   of CV 1 and of CV 2 (press to reset to 1x).
///   Overlay: gates add to whatever else drives them, a CV only follows you while you touch it.
///   Take: the four gates only do what you play, and the CVs stay where you leave them (or spring back to 0 V).
/// Horizontal encoder zooms CV 1, vertical encoder zooms CV 2 (1x to 8x, centred on the current value).
/// Select encoder: slew. BACK: return.
class ManualView final : public ClipView {
public:
	ManualView() = default;

	bool opened() override;
	void focusRegained() override;
	UIType getUIType() override { return UIType::MANUAL; }
	UIModControllableContext getUIModControllableContext() override { return UIModControllableContext::CLIP; }

	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true) override;
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;
	void graphicsRoutine() override;
	ActionResult timerCallback() override;

	ActionResult buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) override;
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	ActionResult horizontalEncoderAction(int32_t offset) override {
		zoomBy(0, offset);
		return ActionResult::DEALT_WITH;
	}
	ActionResult verticalEncoderAction(int32_t offset, bool inCardRoutine) override {
		zoomBy(1, offset);
		return ActionResult::DEALT_WITH;
	}
	void selectEncoderAction(int8_t offset) override;

private:
	void showValuePopup(char const* text);
	void showNamePopup(char const* text);
	void refreshOLED();
	void showSlew();
	void showZoom(int32_t ch);
	void zoomBy(int32_t ch, int32_t offset);

	uint32_t lastSignature_ = 0xFFFFFFFF;
};

extern ManualView manualView;
