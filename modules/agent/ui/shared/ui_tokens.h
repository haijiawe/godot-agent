/**************************************************************************/
/*  ui_tokens.h                                                           */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "core/math/color.h"

namespace agent {
namespace ui_tokens {

// Shared colour tokens for the Agent Dock UI. Values are intentionally
// identical to the literals they replace; named so theme work can retarget
// a role in one place instead of grepping every call site.
inline const Color kPanelDeep = Color(0.052f, 0.060f, 0.075f, 0.985f);
inline const Color kScrim = Color(0, 0, 0, 0.52f);
inline const Color kScrimSoft = Color(0, 0, 0, 0.14f);
inline const Color kSelectionWash = Color(0.34f, 0.48f, 0.66f, 0.45f);
inline const Color kTransparent = Color(0, 0, 0, 0);
inline const Color kWashA04 = Color(1, 1, 1, 0.04f);
inline const Color kWashA05 = Color(1, 1, 1, 0.05f);
inline const Color kWashA055 = Color(1, 1, 1, 0.055f);
inline const Color kWashA06 = Color(1, 1, 1, 0.06f);
inline const Color kWashA065 = Color(1, 1, 1, 0.065f);
inline const Color kWashA07 = Color(1, 1, 1, 0.07f);
inline const Color kWashA09 = Color(1, 1, 1, 0.09f);
inline const Color kWashA10 = Color(1, 1, 1, 0.10f);
inline const Color kWashA12 = Color(1, 1, 1, 0.12f);
inline const Color kWashA65 = Color(1, 1, 1, 0.65f);
inline const Color kWashA72 = Color(1, 1, 1, 0.72f);
inline const Color kWashA75 = Color(1, 1, 1, 0.75f);

inline const Color kAccentDark = Color(0.1922f, 0.3569f, 0.7608f);
inline const Color kAccentDeep = Color(0.2549f, 0.4431f, 0.9020f);
inline const Color kAccentMid = Color(0.3451f, 0.5333f, 0.9608f);
inline const Color kFailRed = Color(1.0f, 0.55f, 0.55f);
inline const Color kFailRedPale = Color(1.0f, 0.66f, 0.66f);
inline const Color kFailRedWarm = Color(1, 0.45f, 0.45f);
inline const Color kInfoBlue = Color(0.52f, 0.72f, 1.0f);
inline const Color kInfoBlueLight = Color(0.78f, 0.89f, 1.0f);
inline const Color kInfoBlueMid = Color(0.58f, 0.78f, 1.0f);
inline const Color kInfoBluePale = Color(0.7f, 0.85f, 1.0f);
inline const Color kInfoBluePale2 = Color(0.65f, 0.85f, 1.0f);
inline const Color kInfoBluePaleAlt = Color(0.62f, 0.80f, 1.0f);
inline const Color kInfoBlueSoft = Color(0.55f, 0.76f, 1.0f);
inline const Color kMutedSoft = Color(0.55f, 0.59f, 0.66f);
inline const Color kNeutralLight = Color(0.8f, 0.8f, 0.8f);
inline const Color kOkGreen = Color(0.55f, 0.88f, 0.6f);
inline const Color kOkGreenAlt = Color(0.55f, 0.85f, 0.6f);
inline const Color kOkGreenBg = Color(0.10f, 0.17f, 0.12f);
inline const Color kOkGreenBgAlt = Color(0.14f, 0.26f, 0.17f);
inline const Color kOkGreenDeep = Color(0.30f, 0.62f, 0.38f);
inline const Color kOkGreenMuted = Color(0.55f, 0.85f, 0.55f);
inline const Color kOkGreenMutedAlt = Color(0.56f, 0.84f, 0.60f);
inline const Color kOkGreenSoft = Color(0.5f, 0.9f, 0.5f);
inline const Color kOkGreenTeal = Color(0.45f, 0.85f, 0.55f);
inline const Color kPanelRaised = Color(0.137f, 0.147f, 0.164f);
inline const Color kTextSoft = Color(0.78f, 0.81f, 0.86f);
inline const Color kWarnAmber = Color(1.0f, 0.72f, 0.32f);
inline const Color kWarnAmberBright = Color(1.0f, 0.76f, 0.32f);
inline const Color kWarnAmberDeep = Color(0.96f, 0.72f, 0.3f);
inline const Color kWarnAmberLight = Color(1.0f, 0.72f, 0.45f);
inline const Color kWarnAmberSoft = Color(1, 0.72f, 0.35f);
inline const Color kWarnGold = Color(1, 0.85f, 0.4f);
inline const Color kWarnGoldLight = Color(1.0f, 0.84f, 0.45f);
inline const Color kWarnGoldSoft = Color(1.0f, 0.78f, 0.35f);
inline const Color kWhite = Color(1, 1, 1);

} // namespace ui_tokens
} // namespace agent
