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

#include "CppUTest/TestHarness.h"
#include "processing/engines/manual_engine.h"

using namespace deluge::manual;

TEST_GROUP(Manual) {
	ManualEngine e;
	int32_t now[kNumCV] = {1000, 2000};
	void setup() override { e.setActive(true); }
};

TEST(Manual, MomentaryFollowsTheFinger) {
	e.gatePress(0, 3, 0);
	CHECK_EQUAL(1, e.gates());
	e.gateRelease(0, 50);
	CHECK_EQUAL(0, e.gates());
}

TEST(Manual, TriggerIsAShortPulse) {
	e.gatePress(1, 0, 100);
	CHECK_EQUAL(2, e.gates());
	e.tick(110);
	CHECK_EQUAL(2, e.gates());
	e.tick(130);
	CHECK_EQUAL(0, e.gates());
	e.gateRelease(1, 140);
	CHECK_EQUAL(0, e.gates());
}

TEST(Manual, ToggleFlipsOnEachTap) {
	e.gatePress(2, 0, 0);
	e.gateRelease(2, 10);
	CHECK_EQUAL(4, e.gates());
	e.gatePress(2, 0, 20);
	e.gateRelease(2, 30);
	CHECK_EQUAL(0, e.gates());
}

TEST(Manual, RatchetRepeatsWhileHeldAtTheRowsRate) {
	e.gatePress(3, 4, 0); // 10 Hz: every 100 ms
	int32_t rises = 0;
	bool was = e.gates() & 8;
	if (was) {
		rises++;
	}
	for (uint32_t t = 1; t <= 1000; t++) {
		e.tick(t);
		bool high = e.gates() & 8;
		if (high && !was) {
			rises++;
		}
		was = high;
	}
	CHECK(rises >= 10 && rises <= 11);
	e.gateRelease(3, 1000);
	for (uint32_t t = 1001; t <= 1300; t++) {
		e.tick(t);
	}
	CHECK_EQUAL(0, e.gates());
}

TEST(Manual, HigherRowsRatchetFaster) {
	CHECK(ManualEngine::ratchetHz(7) > ManualEngine::ratchetHz(0));
}

TEST(Manual, ChangingModeLetsGoOfTheGate) {
	e.gatePress(0, 0, 0);
	e.setGateMode(0, GateMode::TOGGLE);
	CHECK_EQUAL(0, e.gates());
}

TEST(Manual, TakeModeSilencesAllFourGates) {
	CHECK_EQUAL(0, e.takenGates());
	e.setMode(Mode::TAKE);
	CHECK_EQUAL(0xF, e.takenGates());
	e.setActive(false);
	CHECK_EQUAL(0, e.takenGates());
}

TEST(Manual, XYPadSetsBothVoltages) {
	e.cvPress(7, 0, now, 0);
	CHECK_EQUAL(3, e.overrideCV());
	CHECK_EQUAL(e.codeForFrac(1000), e.code(0));
	CHECK_EQUAL(0, e.code(1));
}

TEST(Manual, OverlayGivesTheCVBackAfterLettingGo) {
	e.cvPress(3, 3, now, 0);
	e.cvRelease(3, 3, 10);
	e.tick(20);
	CHECK_EQUAL(3, e.overrideCV()); // still in the grace period
	e.tick(60);
	CHECK_EQUAL(0, e.overrideCV());
}

TEST(Manual, SlidingAFingerDoesNotLetGo) {
	e.cvPress(1, 1, now, 0);
	e.cvRelease(1, 1, 100);
	e.cvPress(2, 1, now, 101);
	e.tick(200);
	CHECK_EQUAL(3, e.overrideCV());
}

TEST(Manual, TakeModeHoldsTheValue) {
	e.setMode(Mode::TAKE);
	e.cvPress(7, 7, now, 0);
	e.cvRelease(7, 7, 10);
	e.tick(100);
	CHECK_EQUAL(3, e.overrideCV());
	CHECK_EQUAL(e.codeForFrac(1000), e.code(0));
}

TEST(Manual, TakeModeReturnGoesBackToZero) {
	e.setMode(Mode::TAKE);
	e.setRelease(Release::RETURN);
	e.cvPress(7, 7, now, 0);
	e.cvRelease(7, 7, 10);
	e.tick(100);
	CHECK_EQUAL(0, e.code(0));
	CHECK_EQUAL(0, e.code(1));
}

TEST(Manual, FadersAreIndependent) {
	e.setLayout(Layout::FADERS);
	e.cvPress(1, 7, now, 0); // fader 1, step 7*4+1 = 29 of 31
	CHECK_EQUAL(1, e.overrideCV());
	CHECK_EQUAL(e.codeForFrac(29 * 1000 / 31), e.code(0));
	e.cvPress(4, 0, now, 1); // fader 2, bottom
	CHECK_EQUAL(3, e.overrideCV());
	CHECK_EQUAL(0, e.code(1));
}

TEST(Manual, FaderTopIsFullRange) {
	e.setLayout(Layout::FADERS);
	e.cvPress(3, 7, now, 0);
	CHECK_EQUAL(e.codeForFrac(1000), e.code(0));
}

TEST(Manual, FiveVoltRangeHalvesTheCode) {
	e.cvPress(7, 0, now, 0);
	int32_t full = e.code(0);
	e.setActive(false);
	e.setActive(true);
	e.setRange(5);
	e.cvPress(7, 0, now, 0);
	CHECK_EQUAL(full / 2, e.code(0));
}

TEST(Manual, SlewGlidesInsteadOfJumping) {
	e.setSlew(2); // 150 ms
	e.cvPress(7, 0, now, 0);
	CHECK_EQUAL(1000, e.code(0)); // starts from where the output was
	e.tick(10);
	int32_t early = e.code(0);
	CHECK(early > 1000 && early < e.codeForFrac(1000));
	for (uint32_t t = 11; t < 2000; t++) {
		e.tick(t);
	}
	CHECK_EQUAL(e.codeForFrac(1000), e.code(0));
}

TEST(Manual, TakeModePicksUpTheCurrentVoltage) {
	e.setMode(Mode::TAKE);
	e.seedCV(now);
	CHECK_EQUAL(3, e.overrideCV());
	CHECK_EQUAL(1000, e.code(0));
	CHECK_EQUAL(2000, e.code(1));
}

TEST(Manual, SwitchingOffReleasesEverything) {
	e.setMode(Mode::TAKE);
	e.gatePress(0, 0, 0);
	e.cvPress(2, 2, now, 0);
	e.setActive(false);
	CHECK_EQUAL(0, e.gates());
	CHECK_EQUAL(0, e.overrideCV());
}

TEST(Manual, InactiveEngineIgnoresPads) {
	e.setActive(false);
	e.gatePress(0, 0, 0);
	e.cvPress(1, 1, now, 0);
	CHECK_EQUAL(0, e.gates());
	CHECK_EQUAL(0, e.overrideCV());
}

TEST(Manual, ZoomNarrowsTheRangeAroundTheCurrentValue) {
	e.cvPress(4, 4, now, 0); // about the middle
	e.cvRelease(4, 4, 1);
	int32_t mid = e.targetFrac(0);
	e.setZoom(0, 2); // 4x
	CHECK_EQUAL(250, e.windowSize(0));
	CHECK(e.windowLo(0) <= mid && mid <= e.windowLo(0) + e.windowSize(0));
	e.cvPress(7, 0, now, 10);
	CHECK_EQUAL(e.windowLo(0) + 250, e.targetFrac(0)); // right edge of the window
	e.cvRelease(7, 0, 11);
	e.cvPress(0, 0, now, 12);
	CHECK_EQUAL(e.windowLo(0), e.targetFrac(0));
}

TEST(Manual, ZoomedPadsGiveFinerSteps) {
	e.setZoom(0, 3);
	e.cvPress(1, 0, now, 0);
	int32_t a = e.targetFrac(0);
	e.cvRelease(1, 0, 1);
	e.cvPress(2, 0, now, 100);
	int32_t b = e.targetFrac(0);
	CHECK(b - a <= 20); // 125 / 7 per pad
}

TEST(Manual, ZoomWindowStaysInsideTheRange) {
	e.cvPress(7, 0, now, 0); // top of the range
	e.setZoom(0, 3);
	CHECK_EQUAL(1000, e.windowLo(0) + e.windowSize(0));
	e.setZoom(0, 0);
	CHECK_EQUAL(0, e.windowLo(0));
}

TEST(Manual, AxesZoomIndependently) {
	e.setZoom(1, 2);
	CHECK_EQUAL(0, e.zoom(0));
	CHECK_EQUAL(2, e.zoom(1));
	e.cvPress(7, 7, now, 0);
	CHECK_EQUAL(1000, e.targetFrac(0));
	CHECK_EQUAL(e.windowLo(1) + 250, e.targetFrac(1));
}

TEST(Manual, SecondFingerAddsAFineOffsetAfterAMoment) {
	e.setLayout(Layout::FADERS);
	e.cvPress(0, 4, now, 0); // coarse: step 16
	int32_t coarse = e.targetFrac(0);
	e.cvPress(3, 7, now, 100); // fine finger at the top of the fader
	e.tick(110);
	CHECK_EQUAL(coarse, e.targetFrac(0)); // not yet counted
	e.tick(200);
	int32_t withFine = e.targetFrac(0);
	CHECK(withFine > coarse);
	CHECK(withFine - coarse <= 125); // at most an eighth of the range
}

TEST(Manual, FineFingerBelowTheMiddleLowersTheValue) {
	e.setLayout(Layout::FADERS);
	e.cvPress(0, 4, now, 0);
	int32_t coarse = e.targetFrac(0);
	e.cvPress(0, 0, now, 100);
	e.tick(300);
	CHECK(e.targetFrac(0) < coarse);
}

TEST(Manual, LettingGoOfTheFineFingerSpringsBack) {
	e.setLayout(Layout::FADERS);
	e.cvPress(0, 4, now, 0);
	int32_t coarse = e.targetFrac(0);
	e.cvPress(3, 7, now, 100);
	e.tick(300);
	e.cvRelease(3, 7, 310);
	CHECK_EQUAL(coarse, e.targetFrac(0));
	CHECK(e.overrideCV() != 0);
}

TEST(Manual, LettingGoOfTheCoarseFingerLeavesTheOtherAsTheValue) {
	e.setLayout(Layout::FADERS);
	e.cvPress(0, 4, now, 0);
	e.cvPress(3, 7, now, 100);
	e.tick(300);
	e.cvRelease(0, 4, 310);
	e.tick(320);
	CHECK_EQUAL(1000, e.targetFrac(0)); // the top pad alone is now the value
}

TEST(Manual, TwoFingersOnDifferentFadersStayIndependent) {
	e.setLayout(Layout::FADERS);
	e.cvPress(1, 2, now, 0);
	e.cvPress(5, 6, now, 1);
	e.tick(300);
	CHECK_EQUAL((2 * 4 + 1) * 1000 / 31, e.targetFrac(0));
	CHECK_EQUAL((6 * 4 + 1) * 1000 / 31, e.targetFrac(1));
}

TEST(Manual, SlideOverlapDoesNotJumpTheValue) {
	e.setLayout(Layout::FADERS);
	e.cvPress(0, 2, now, 0);
	e.cvPress(1, 2, now, 100); // new pad down before the old one lifts
	e.cvRelease(0, 2, 120);
	e.tick(130);
	CHECK_EQUAL((2 * 4 + 1) * 1000 / 31, e.targetFrac(0));
}

TEST(Manual, XYSecondFingerAddsToBothAxes) {
	e.cvPress(3, 3, now, 0);
	int32_t cx = e.targetFrac(0);
	int32_t cy = e.targetFrac(1);
	e.cvPress(7, 7, now, 100);
	e.tick(300);
	CHECK(e.targetFrac(0) > cx);
	CHECK(e.targetFrac(1) > cy);
}
