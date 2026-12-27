/* SPDX-License-Identifier: BSD-3-Clause */
#pragma once

#include "../../artwork/blood-gothic/geometry.h"

struct ImVec2;
struct ImDrawList;

namespace apology_skin
{
	using blood_gothic::Sprite;
	bool paint(ImDrawList *draw, Sprite sprite, const ImVec2 &min, const ImVec2 &max,
		bool hovered = false, bool tint = true);
}
