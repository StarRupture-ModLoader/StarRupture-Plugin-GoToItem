// Unit test for the pin projection (gotoitem_pins_math) and for which arrows and map mark styles a
// target gets (the helpers in gotoitem_pins.h), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\pins_test.cpp "GoToItem\Go To Item\gotoitem_state.cpp" /Fe:pins_test.exe && pins_test.exe

#include "gotoitem_pins.h"
#include "gotoitem_pins_math.h"
#include "gotoitem_pins_plan.h"
#include "gotoitem_state.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace GoToItemPinsMath;

static int g_fail = 0;
#define CHECK(cond)                                                                                                                        \
	do                                                                                                                                     \
	{                                                                                                                                      \
		if (!(cond))                                                                                                                       \
		{                                                                                                                                  \
			++g_fail;                                                                                                                      \
			std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                            \
		}                                                                                                                                  \
	} while (0)
static bool Near(double a, double b, double eps = 0.01)
{
	return std::fabs(a - b) <= eps;
}

static const float kW = 1920.0f, kH = 1080.0f, kMargin = 40.0f;

static Pose Cam(double yaw = 0.0, double pitch = 0.0, double roll = 0.0, double fov = 90.0)
{
	Pose p;
	p.yawDeg   = yaw;
	p.pitchDeg = pitch;
	p.rollDeg  = roll;
	p.fovDeg   = fov;
	return p;
}

int main()
{
	// Straight ahead: the centre of the screen.
	{
		const Result r = Project(Cam(), 1000, 0, 0, kW, kH, kMargin);
		CHECK(r.valid && r.inFront && r.onScreen);
		CHECK(Near(r.x, kW * 0.5) && Near(r.y, kH * 0.5));
		CHECK(Near(r.depth, 1000.0));
	}

	// Right edge of a 90 degree horizontal view is at depth == right offset.
	{
		const Result r = Project(Cam(), 1000, 500, 0, kW, kH, 0.0f);
		CHECK(r.onScreen && Near(r.x, kW * 0.75));
		const Result up = Project(Cam(), 1000, 0, 100, kW, kH, 0.0f); // up is toward y = 0
		CHECK(up.onScreen && up.y < kH * 0.5);
	}

	// A different yaw and pitch: a point along the view direction is still centred.
	{
		const double d2r = kPi / 180.0;
		const double yaw = 130.0, pitch = 25.0;
		const double fx = std::cos(pitch * d2r) * std::cos(yaw * d2r);
		const double fy = std::cos(pitch * d2r) * std::sin(yaw * d2r);
		const double fz = std::sin(pitch * d2r);
		Pose         p  = Cam(yaw, pitch);
		p.x             = 500;
		p.y             = -300;
		p.z             = 200;
		const Result r  = Project(p, p.x + fx * 2000, p.y + fy * 2000, p.z + fz * 2000, kW, kH, kMargin);
		CHECK(r.inFront && r.onScreen && Near(r.x, kW * 0.5, 0.05) && Near(r.y, kH * 0.5, 0.05));
	}

	// Yaw 90 looks along +Y; +X is then to the left.
	{
		const Result ahead = Project(Cam(90.0), 0, 1000, 0, kW, kH, kMargin);
		CHECK(ahead.onScreen && Near(ahead.x, kW * 0.5));
		const Result side = Project(Cam(90.0), 300, 1000, 0, kW, kH, 0.0f);
		CHECK(side.onScreen && side.x < kW * 0.5);
	}

	// Roll of 180 degrees mirrors left and right and up and down.
	{
		const Result r = Project(Cam(0, 0, 180.0), 1000, 500, 0, kW, kH, 0.0f);
		CHECK(r.onScreen && Near(r.x, kW * 0.25));
		const Result u = Project(Cam(0, 0, 180.0), 1000, 0, 100, kW, kH, 0.0f);
		CHECK(u.onScreen && u.y > kH * 0.5);
	}

	// Behind the camera: never on screen, never mirrored into the view.
	{
		const Result r = Project(Cam(), -1000, 0, 0, kW, kH, kMargin);
		CHECK(r.valid && !r.inFront && !r.onScreen);
		CHECK(Near(r.x, kW * 0.5) && Near(r.y, kH - kMargin)); // exactly behind: bottom edge
		CHECK(Near(r.arrowRad, kPi * 0.5));

		const Result right = Project(Cam(), -1000, 800, 0, kW, kH, kMargin);
		CHECK(!right.onScreen && Near(right.x, kW - kMargin) && Near(right.y, kH * 0.5));
		CHECK(Near(right.arrowRad, 0.0));

		const Result left = Project(Cam(), -1000, -800, 0, kW, kH, kMargin);
		CHECK(!left.onScreen && Near(left.x, kMargin));
		CHECK(Near(std::fabs(left.arrowRad), kPi));

		const Result above = Project(Cam(), -1000, 0, 800, kW, kH, kMargin);
		CHECK(!above.onScreen && Near(above.y, kMargin) && Near(above.arrowRad, -kPi * 0.5));
	}

	// In front but off each edge: clamped to that edge, arrow points outward.
	{
		const Result right = Project(Cam(), 1000, 3000, 0, kW, kH, kMargin);
		CHECK(right.inFront && !right.onScreen);
		CHECK(Near(right.x, kW - kMargin) && Near(right.y, kH * 0.5) && Near(right.arrowRad, 0.0));

		const Result left = Project(Cam(), 1000, -3000, 0, kW, kH, kMargin);
		CHECK(!left.onScreen && Near(left.x, kMargin) && Near(std::fabs(left.arrowRad), kPi));

		const Result top = Project(Cam(), 1000, 0, 3000, kW, kH, kMargin);
		CHECK(!top.onScreen && Near(top.y, kMargin) && Near(top.x, kW * 0.5) && Near(top.arrowRad, -kPi * 0.5));

		const Result bottom = Project(Cam(), 1000, 0, -3000, kW, kH, kMargin);
		CHECK(!bottom.onScreen && Near(bottom.y, kH - kMargin) && Near(bottom.arrowRad, kPi * 0.5));

		// A corner: both axes out, the clamp stays inside the inset rectangle on the diagonal.
		const Result corner = Project(Cam(), 1000, 3000, 3000, kW, kH, kMargin);
		CHECK(!corner.onScreen && corner.x <= kW - kMargin + 0.01 && corner.y >= kMargin - 0.01);
		CHECK(Near(corner.x, kW - kMargin) || Near(corner.y, kMargin));
	}

	// Inside the screen but within the margin of the edge: clamped to the inset, continuous.
	{
		const Result r = Project(Cam(), 1000, 990, 0, kW, kH, kMargin); // x = 0.995 * W
		CHECK(!r.onScreen && Near(r.x, kW - kMargin) && Near(r.y, kH * 0.5));
	}

	// Near the near plane.
	{
		const Result close = Project(Cam(), 5, 1, 0, kW, kH, kMargin); // 5 cm ahead, 1 cm right
		CHECK(close.inFront);
		const Result onPlane = Project(Cam(), 0.5, 100, 0, kW, kH, kMargin); // closer than the near plane, to the right
		CHECK(!onPlane.inFront && !onPlane.onScreen && Near(onPlane.arrowRad, 0.0) && Near(onPlane.x, kW - kMargin));
		const Result atCamera = Project(Cam(), 0, 0, 0, kW, kH, kMargin); // on the camera itself
		CHECK(atCamera.valid && !atCamera.inFront && !atCamera.onScreen);
		CHECK(std::isfinite(atCamera.x) && std::isfinite(atCamera.y));
	}

	// Aspect ratios other than 16:9. At 90 degrees horizontal, a point at
	// right == up == depth/2 lands a quarter in from the right edge, and
	// aspect/4 of the height from the top.
	{
		const float widths[]  = { 2560.0f, 1440.0f, 1920.0f };
		const float heights[] = { 1080.0f, 1080.0f, 1440.0f }; // 21:9, 4:3, 4:3 wide
		for (int i = 0; i < 3; ++i)
		{
			const double aspect   = static_cast<double>(widths[i]) / heights[i];
			const double halfVert = 1.0 / aspect; // tan of the vertical half angle at 90 deg horizontal
			const Result r        = Project(Cam(), 1000, 500, 1000 * halfVert * 0.5, widths[i], heights[i], 0.0f);
			CHECK(r.onScreen);
			CHECK(Near(r.x, widths[i] * 0.75));
			CHECK(Near(r.y, heights[i] * 0.25));
		}
		// The same world point, above the centre, is higher up on the wide screen.
		const Result wide = Project(Cam(), 1000, 0, 200, 2560.0f, 1080.0f, 0.0f);
		const Result tall = Project(Cam(), 1000, 0, 200, 1440.0f, 1080.0f, 0.0f);
		CHECK(wide.y < tall.y && wide.y < 540.0f); // the wide screen's vertical field is narrower: nearer the top edge
	}

	// A narrower field of view pushes a point outward.
	{
		const Result wide   = Project(Cam(0, 0, 0, 90.0), 1000, 200, 0, kW, kH, 0.0f);
		const Result narrow = Project(Cam(0, 0, 0, 60.0), 1000, 200, 0, kW, kH, 0.0f);
		CHECK(narrow.x > wide.x);
	}

	// Bad input gives no position.
	{
		CHECK(!Project(Cam(), 1000, 0, 0, 0.0f, kH, kMargin).valid);
		CHECK(!Project(Cam(0, 0, 0, 0.0), 1000, 0, 0, kW, kH, kMargin).valid);
		CHECK(!Project(Cam(), std::nan(""), 0, 0, kW, kH, kMargin).valid);
	}

	// ---- The locator -------------------------------------------------------------------
	const Metrics met = MetricsFor(16.0f);
	const float   lw = 40.0f, lh = 16.0f; // a distance label's size
	auto          Inside = [](const Layout& l, float w, float h)
	{ return l.minX >= -0.001f && l.minY >= -0.001f && l.maxX <= w + 0.001f && l.maxY <= h + 0.001f; };

	// Sizes come from the font size: they scale with it and nothing is fixed in pixels.
	{
		const Metrics big = MetricsFor(32.0f);
		CHECK(Near(big.iconRadius, met.iconRadius * 2.0) && Near(big.arrowLen, met.arrowLen * 2.0) && Near(big.gap, met.gap * 2.0));
		CHECK(met.arrowLen > met.arrowHalfWidth && met.iconRadius > 0.0f && met.edge > 0.0f);
		// The ring (twice the outline) and the letter's shadow (the outline) scale with the
		// font too, and never fall under one pixel on a small font.
		CHECK(Near(big.outline, met.outline * 2.0) && Near(met.outline, 1.6));
		CHECK(Near(MetricsFor(8.0f).outline, 1.0) && Near(MetricsFor(0.0f).outline, 1.0));
	}

	// The tracker size: kept within 50 to 200, and the one factor that scales every part.
	{
		CHECK(ClampTrackerPercent(100) == 100 && ClampTrackerPercent(50) == 50 && ClampTrackerPercent(200) == 200);
		CHECK(ClampTrackerPercent(49) == 50 && ClampTrackerPercent(0) == 50 && ClampTrackerPercent(-30) == 50);
		CHECK(ClampTrackerPercent(201) == 200 && ClampTrackerPercent(100000) == 200);
		CHECK(Near(TrackerScale(100), 1.0) && Near(TrackerScale(50), 0.5) && Near(TrackerScale(200), 2.0));
		CHECK(Near(TrackerScale(10), 0.5) && Near(TrackerScale(999), 2.0)); // out of range: clamped
		CHECK(kTrackerPercentDefault == 100);

		// The label's font size is part of the metrics, so the text scales with the icon and arrow.
		CHECK(Near(met.fontSize, 16.0) && Near(MetricsFor(0.0f).fontSize, 0.0));
		const Metrics half = MetricsFor(16.0f * TrackerScale(50));
		const Metrics dbl  = MetricsFor(16.0f * TrackerScale(200));
		CHECK(Near(half.fontSize, 8.0) && Near(dbl.fontSize, 32.0));
		CHECK(Near(half.iconRadius, met.iconRadius * 0.5) && Near(dbl.iconRadius, met.iconRadius * 2.0));
		CHECK(Near(half.arrowLen, met.arrowLen * 0.5) && Near(dbl.arrowLen, met.arrowLen * 2.0));
		CHECK(Near(half.gap, met.gap * 0.5) && Near(dbl.gap, met.gap * 2.0));
	}

	// On screen: the tip is on the target, the arrow points down, the label is above the arrow
	// and the icon above the label, all on one vertical line.
	{
		const Layout l = Locate(Cam(), 1000, 200, -100, kW, kH, met, lw, lh); // right of and below the centre
		const Result p = Project(Cam(), 1000, 200, -100, kW, kH, met.edge);
		CHECK(l.valid && l.atTarget && p.onScreen);
		CHECK(Near(l.tipX, p.x) && Near(l.tipY, p.y));
		CHECK(Near(l.dirX, 0.0) && Near(l.dirY, 1.0));
		CHECK(Near(l.baseX, l.tipX) && Near(l.baseY, l.tipY - met.arrowLen));
		CHECK(Near(l.labelX, l.tipX) && Near(l.iconX, l.tipX));
		CHECK(Near(l.labelY, l.tipY - met.arrowLen - met.gap - lh * 0.5));    // label sits above the arrow
		CHECK(Near(l.iconY, l.labelY - lh * 0.5 - met.gap - met.iconRadius)); // icon above the label
		CHECK(l.iconY < l.labelY && l.labelY < l.baseY && l.baseY < l.tipY);
		CHECK(Inside(l, kW, kH));
	}

	// On screen without a label: the icon follows the arrow directly.
	{
		const Layout l = Locate(Cam(), 1000, 0, 0, kW, kH, met, 0.0f, 0.0f);
		CHECK(l.valid && l.atTarget);
		CHECK(Near(l.iconY, l.tipY - met.arrowLen - met.gap - met.iconRadius));
	}

	// On screen, but too near the top for the group above it: it is placed at the edge instead,
	// the arrow pointing up toward the target.
	{
		const Layout l    = Locate(Cam(), 1000, 0, 450, kW, kH, met, lw, lh); // about 108 px from the top: room for the group
		const Layout high = Locate(Cam(), 1000, 0, 520, kW, kH, met, lw, lh); // about 41 px from the top: inside, but no room above
		CHECK(l.valid && l.atTarget);
		CHECK(high.valid && !high.atTarget && Inside(high, kW, kH));
		CHECK(high.dirY < -0.9f && high.iconY > high.tipY);
	}

	// Off screen, each edge: the tip is on the inset edge, the arrow points out, the label and
	// the icon follow toward the centre, the group is inside the screen.
	{
		struct Case
		{
			double ty, tz;
			double dx, dy;
		};
		const Case cases[] = {
			{ 3000, 0, 1.0, 0.0 },   // right
			{ -3000, 0, -1.0, 0.0 }, // left
			{ 0, 3000, 0.0, -1.0 },  // above
			{ 0, -3000, 0.0, 1.0 },  // below
		};
		for (const Case& c : cases)
		{
			const Layout l = Locate(Cam(), 1000, c.ty, c.tz, kW, kH, met, lw, lh);
			CHECK(l.valid && !l.atTarget);
			CHECK(Near(l.dirX, c.dx) && Near(l.dirY, c.dy));
			CHECK(Inside(l, kW, kH));
			// Walking from the tip along the opposite of the arrow: base, label, icon.
			const double sBase  = (l.tipX - l.baseX) * l.dirX + (l.tipY - l.baseY) * l.dirY;
			const double sLabel = (l.tipX - l.labelX) * l.dirX + (l.tipY - l.labelY) * l.dirY;
			const double sIcon  = (l.tipX - l.iconX) * l.dirX + (l.tipY - l.iconY) * l.dirY;
			CHECK(Near(sBase, met.arrowLen) && sLabel > sBase && sIcon > sLabel);
		}
		const Layout right = Locate(Cam(), 1000, 3000, 0, kW, kH, met, lw, lh);
		CHECK(Near(right.tipX, kW - met.edge) && Near(right.tipY, kH * 0.5));
		CHECK(right.iconX < right.labelX && right.labelX < right.baseX);
		const Layout top = Locate(Cam(), 1000, 0, 3000, kW, kH, met, lw, lh);
		CHECK(Near(top.tipY, met.edge) && top.iconY > top.labelY && top.labelY > top.baseY);
	}

	// Off screen, each corner: still inside, the arrow points diagonally outward, the tip is on the ray from the centre.
	{
		const double ys[] = { 3000, -3000 };
		const double zs[] = { 3000, -3000 };
		for (double ty : ys)
			for (double tz : zs)
			{
				const Layout l = Locate(Cam(), 1000, ty, tz, kW, kH, met, lw, lh);
				CHECK(l.valid && !l.atTarget && Inside(l, kW, kH));
				CHECK((ty > 0) == (l.dirX > 0.0f) && (tz > 0) == (l.dirY < 0.0f));
				const double cross = (l.tipX - kW * 0.5) * l.dirY - (l.tipY - kH * 0.5) * l.dirX; // the tip is on the ray from the centre
				CHECK(std::fabs(cross) < 1.0);
			}
	}

	// Behind the camera: edge mode, the arrow points the way to turn; exactly behind: down.
	{
		const Layout right = Locate(Cam(), -1000, 800, 0, kW, kH, met, lw, lh);
		CHECK(right.valid && !right.atTarget && Near(right.dirX, 1.0) && Near(right.dirY, 0.0) && Inside(right, kW, kH));
		const Layout behind = Locate(Cam(), -1000, 0, 0, kW, kH, met, lw, lh);
		CHECK(behind.valid && !behind.atTarget && Near(behind.dirY, 1.0) && Near(behind.tipY, kH - met.edge) && Inside(behind, kW, kH));
		const Layout leftUp = Locate(Cam(), -1000, -800, 600, kW, kH, met, lw, lh);
		CHECK(!leftUp.atTarget && leftUp.dirX < 0.0f && leftUp.dirY < 0.0f && Inside(leftUp, kW, kH));
	}

	// The group is inside the screen for every direction, a few screens and label sizes, and the
	// camera sitting on the target.
	{
		const float sizes[][2]  = { { 1920, 1080 }, { 1280, 720 }, { 800, 600 }, { 2560, 1080 } };
		const float labels[][2] = { { 0, 0 }, { 40, 16 }, { 72, 16 } };
		for (const auto& sz : sizes)
			for (const auto& lb : labels)
			{
				const Metrics mm = MetricsFor(sz[1] / 66.0f);
				for (int deg = 0; deg < 360; deg += 7)
				{
					const double a = deg * kPi / 180.0;
					// A target at an angle around the view, behind and in front.
					for (double depth : { 1000.0, -1000.0 })
					{
						const Layout l = Locate(Cam(), depth, std::cos(a) * 4000.0, std::sin(a) * 4000.0, sz[0], sz[1], mm, lb[0], lb[1]);
						CHECK(l.valid && Inside(l, sz[0], sz[1]));
					}
					const Layout close = Locate(Cam(), 1000, std::cos(a) * 900.0, std::sin(a) * 500.0, sz[0], sz[1], mm, lb[0], lb[1]);
					CHECK(close.valid && Inside(close, sz[0], sz[1]));
				}
			}
		const Layout onCamera = Locate(Cam(), 0, 0, 0, kW, kH, met, lw, lh);
		CHECK(onCamera.valid && Inside(onCamera, kW, kH));
		CHECK(!Locate(Cam(), 1000, 0, 0, 0.0f, kH, met, lw, lh).valid);
	}

	// Distance text.
	{
		char b[32];
		FormatDistance(85.0f, b, sizeof b);
		CHECK(std::string(b) == "85 m");
		FormatDistance(0.0f, b, sizeof b);
		CHECK(std::string(b) == "0 m");
		FormatDistance(84.6f, b, sizeof b);
		CHECK(std::string(b) == "85 m");
		FormatDistance(999.0f, b, sizeof b);
		CHECK(std::string(b) == "999 m");
		FormatDistance(999.6f, b, sizeof b);
		CHECK(std::string(b) == "1.0 km"); // never "1000 m"
		FormatDistance(1000.0f, b, sizeof b);
		CHECK(std::string(b) == "1.0 km");
		FormatDistance(1234.0f, b, sizeof b);
		CHECK(std::string(b) == "1.2 km");
		FormatDistance(9940.0f, b, sizeof b);
		CHECK(std::string(b) == "9.9 km");
		FormatDistance(9960.0f, b, sizeof b);
		CHECK(std::string(b) == "10 km");
		FormatDistance(12500.0f, b, sizeof b);
		CHECK(std::string(b) == "13 km");
		FormatDistance(-1.0f, b, sizeof b);
		CHECK(b[0] == '\0');
		FormatDistance(std::nanf(""), b, sizeof b);
		CHECK(b[0] == '\0');
		char tiny[4];
		FormatDistance(123456.0f, tiny, sizeof tiny);
		CHECK(tiny[3] == '\0'); // truncated, never overrun
	}

	// The fallback letter.
	{
		CHECK(FirstLetter("iron ore") == "I");
		CHECK(FirstLetter("Cave") == "C");
		CHECK(FirstLetter("7 base") == "7");
		CHECK(FirstLetter("").empty() && FirstLetter(" x").empty());
		CHECK(FirstLetter("\xC3\x89t\xC3\xA9") == "\xC3\x89"); // a two-byte character comes whole
	}

	// Which arrows a target gets.
	{
		using GoToItemState::ItemView;
		using GoToItemState::PickView;
		using GoToItemState::SourceView;
		struct Arrow
		{
			double x, y, z;
			float  meters;
		};
		auto arrows = [](const ItemView& item)
		{
			std::vector<Arrow> out;
			GoToItemPins::ForEachArrow(item, [&](double x, double y, double z, float m) { out.push_back({ x, y, z, m }); });
			return out;
		};
		auto source = [](uint64_t key, double x, uint32_t flags, float meters)
		{
			SourceView s;
			s.key            = key;
			s.x              = x;
			s.y              = x * 2;
			s.z              = x * 3;
			s.flags          = flags;
			s.distanceMeters = meters;
			return s;
		};
		auto pick = [](uint64_t key, double x, bool located, bool listed, float meters)
		{
			PickView p;
			p.key            = key;
			p.x              = x;
			p.y              = x * 2;
			p.z              = x * 3;
			p.located        = located;
			p.listed         = listed;
			p.distanceMeters = meters;
			return p;
		};

		ItemView item;
		CHECK(arrows(item).empty()); // nothing known: no arrow

		// Nearest mode: one arrow, at the nearest source (the first).
		item.sources = { source(1, 10, GOTO_SOURCE_NEAREST, 5.0f), source(2, 20, 0, 9.0f), source(3, 30, 0, 12.0f) };
		{
			const std::vector<Arrow> a = arrows(item);
			CHECK(a.size() == 1 && Near(a[0].x, 10) && Near(a[0].y, 20) && Near(a[0].z, 30) && a[0].meters == 5.0f);
		}

		// Picks: one arrow per located pick, in pick order, none at the nearest.
		item.picks = { pick(2, 20, true, true, 9.0f), pick(3, 30, true, true, 12.0f) };
		item.sources[1].flags |= GOTO_SOURCE_SELECTED;
		item.sources[2].flags |= GOTO_SOURCE_SELECTED;
		{
			const std::vector<Arrow> a = arrows(item);
			CHECK(a.size() == 2 && Near(a[0].x, 20) && Near(a[1].x, 30) && a[1].meters == 12.0f);
		}

		// A pick that dropped out of the list still has its arrow, at its last spot.
		item.picks.push_back(pick(9, 90, true, false, 400.0f));
		{
			const std::vector<Arrow> a = arrows(item);
			CHECK(a.size() == 3 && Near(a[2].x, 90) && a[2].meters == 400.0f);
		}

		// A pick with no position yet has no arrow; with no other located pick the nearest shows.
		ItemView bare;
		bare.sources = { source(1, 10, GOTO_SOURCE_NEAREST, 5.0f), source(2, 20, 0, 9.0f), source(3, 30, 0, 12.0f) };
		bare.picks   = { pick(77, 0, false, false, -1.0f) };
		{
			const std::vector<Arrow> a = arrows(bare);
			CHECK(a.size() == 1 && Near(a[0].x, 10));
		}
		bare.picks.push_back(pick(2, 20, true, true, 9.0f));
		bare.sources[1].flags |= GOTO_SOURCE_SELECTED;
		{
			const std::vector<Arrow> a = arrows(bare);
			CHECK(a.size() == 1 && Near(a[0].x, 20));
		}

		// Many picks: one arrow each, no cap in the helper (the tracker cap lives in the state).
		ItemView many;
		for (int i = 0; i < 40; ++i)
			many.picks.push_back(pick(100 + i, i, true, false, 1.0f));
		CHECK(arrows(many).size() == 40);

		// The colour cycles after the palette's 7 slots (a target's arrows all take the one colour of its ItemView).
		CHECK(GoToItemState::kPaletteSize == 7);
		for (int slot = 0; slot < 21; ++slot)
			CHECK(GoToItemState::PaletteColor(slot) == GoToItemState::PaletteColor(slot % 7));
		CHECK(GoToItemState::PaletteColor(0) != GoToItemState::PaletteColor(1));
		CHECK(GoToItemState::PaletteColor(7) == GoToItemState::PaletteColor(0));
		CHECK(GoToItemState::PaletteColor(8) == GoToItemState::PaletteColor(1));
		CHECK(GoToItemState::PaletteColor(63) == GoToItemState::PaletteColor(0));

		// Which style each location gets on the map.
		using GoToItemPins::MarkStyle;
		struct Mark
		{
			double    x;
			MarkStyle style;
		};
		auto marks = [](const ItemView& v)
		{
			std::vector<Mark> out;
			GoToItemPins::ForEachMark(v, [&](double x, double, MarkStyle s) { out.push_back({ x, s }); });
			return out;
		};

		CHECK(marks(ItemView{}).empty());

		// No picks: every listed location, the nearest in its own style.
		ItemView nearest;
		nearest.sources = { source(1, 10, GOTO_SOURCE_NEAREST, 5.0f), source(2, 20, 0, 9.0f), source(3, 30, 0, 12.0f) };
		{
			const std::vector<Mark> m = marks(nearest);
			CHECK(m.size() == 3);
			CHECK(m[0].style == MarkStyle::Nearest && m[1].style == MarkStyle::Plain && m[2].style == MarkStyle::Plain);
		}

		// Picks: the picked ones are Picked, the nearest goes back to Plain (it has no arrow now).
		nearest.picks = { pick(3, 30, true, true, 12.0f) };
		nearest.sources[2].flags |= GOTO_SOURCE_SELECTED;
		{
			const std::vector<Mark> m = marks(nearest);
			CHECK(m.size() == 3);
			CHECK(m[0].style == MarkStyle::Plain && m[1].style == MarkStyle::Plain && m[2].style == MarkStyle::Picked);
		}
		{
			// The nearest is picked too: it is Picked, not Nearest.
			ItemView both = nearest;
			both.sources[0].flags |= GOTO_SOURCE_SELECTED;
			both.picks.push_back(pick(1, 10, true, true, 5.0f));
			const std::vector<Mark> m = marks(both);
			CHECK(m.size() == 3 && m[0].style == MarkStyle::Picked && m[1].style == MarkStyle::Plain && m[2].style == MarkStyle::Picked);
		}

		// A pick that dropped out of the list is added as a Picked mark at its last spot; once it is in the list it is not doubled.
		nearest.picks.push_back(pick(9, 90, true, false, 400.0f));
		{
			const std::vector<Mark> m = marks(nearest);
			CHECK(m.size() == 4 && Near(m[3].x, 90) && m[3].style == MarkStyle::Picked);
		}

		// A pick with no position makes no mark and leaves the nearest in its style.
		ItemView unplaced;
		unplaced.sources = { source(1, 10, GOTO_SOURCE_NEAREST, 5.0f), source(2, 20, 0, 9.0f) };
		unplaced.picks   = { pick(77, 0, false, false, -1.0f) };
		{
			const std::vector<Mark> m = marks(unplaced);
			CHECK(m.size() == 2 && m[0].style == MarkStyle::Nearest && m[1].style == MarkStyle::Plain);
		}

		// Every mark with an arrow agrees with the arrows: each Picked or Nearest mark has one, and the counts match.
		for (const ItemView* v : { &item, &bare, &nearest, &unplaced })
		{
			size_t withArrow = 0;
			for (const Mark& m : marks(*v))
				withArrow += m.style != MarkStyle::Plain ? 1 : 0;
			CHECK(withArrow == arrows(*v).size());
		}
	}

	std::printf(g_fail ? "FAILED: %d check(s)\n" : "pins_test: all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}
