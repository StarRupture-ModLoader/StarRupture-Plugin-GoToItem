#pragma once

/// @file
/// The projection and layout behind the screen pins: a world point to a screen position from the camera's location, rotation and field
/// of view (Project), then the locator layout of arrow, distance label and icon on one line through the target (Locate), the distance
/// text and the icon's fallback letter. Plain doubles, no SDK or ImGui types, so it can be tested outside the game, and safe on any
/// thread.
///
/// Unreal's convention: left handed, X forward, Y right, Z up, rotations in degrees (pitch up is positive, yaw turns toward +Y). The
/// field of view is the horizontal one, as the camera manager reports it. The aspect ratio is the screen's own width over height.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

/// Projection, locator layout and distance text for the screen pins.
namespace GoToItemPinsMath
{
	/// Pi.
	constexpr double kPi = 3.14159265358979323846;

	/// A point closer than this in front of the camera counts as not in front of it (world units, cm): the division by depth is not
	/// trusted below it.
	constexpr double kNearPlane = 1.0;

	/// A camera: where it is, how it is turned and how wide it sees.
	struct Pose
	{
		double x = 0.0, y = 0.0, z = 0.0; ///< Camera location.
		double pitchDeg = 0.0, yawDeg = 0.0, rollDeg = 0.0;
		double fovDeg = 90.0; ///< Horizontal.
	};

	/// Where a world point lands on the screen.
	struct Result
	{
		bool  valid    = false;   ///< False when the point could not be projected.
		bool  inFront  = false;   ///< In front of the near plane.
		bool  onScreen = false;   ///< Inside the screen inset by the margin, at its real position.
		float x = 0.0f, y = 0.0f; ///< Screen pixels; on the inset edge when not onScreen.
		float arrowRad = 0.0f;    ///< Screen direction toward the target, 0 = right, pi/2 = down.
		float depth    = 0.0f;    ///< Distance along the view direction, cm (negative behind).
	};

	/// The camera's forward, right and up unit axes, as Unreal's FRotationMatrix gives them.
	struct Axes
	{
		double fx, fy, fz, rx, ry, rz, ux, uy, uz;
	};

	/// The camera axes for a rotation in degrees.
	inline Axes AxesOf(double pitchDeg, double yawDeg, double rollDeg)
	{
		const double d2r = kPi / 180.0;
		const double sp = std::sin(pitchDeg * d2r), cp = std::cos(pitchDeg * d2r);
		const double sy = std::sin(yawDeg * d2r), cy = std::cos(yawDeg * d2r);
		const double sr = std::sin(rollDeg * d2r), cr = std::cos(rollDeg * d2r);
		Axes         a;
		a.fx = cp * cy;
		a.fy = cp * sy;
		a.fz = sp;
		a.rx = sr * sp * cy - cr * sy;
		a.ry = sr * sp * sy + cr * cy;
		a.rz = -sr * cp;
		a.ux = -(cr * sp * cy + sr * sy);
		a.uy = cy * sr - cr * sp * sy;
		a.uz = cr * cp;
		return a;
	}

	/// Projects a world point onto a screen. A point behind the camera, or off the screen, is moved to the screen edge, inset by
	/// `margin`, along the direction the player has to turn to face it; arrowRad then points that way. A point exactly behind the
	/// camera goes to the bottom edge.
	/// @param tx, ty, tz World point, cm.
	/// @param width, height Screen size, pixels.
	/// @param margin Inset of the edge, pixels; treated as 0 when negative or too large for the screen.
	/// @return valid is false for a screen of 1 pixel or less, a field of view outside 1 to 179 degrees, or values that are not finite.
	inline Result Project(const Pose& pose, double tx, double ty, double tz, float width, float height, float margin)
	{
		Result out;
		if (!(width > 1.0f) || !(height > 1.0f) || !(pose.fovDeg > 1.0) || !(pose.fovDeg < 179.0)) return out;
		if (!std::isfinite(tx + ty + tz + pose.x + pose.y + pose.z + pose.pitchDeg + pose.yawDeg + pose.rollDeg)) return out;
		if (!(margin >= 0.0f) || margin * 2.0f >= width || margin * 2.0f >= height) margin = 0.0f;
		out.valid = true;

		const Axes   a  = AxesOf(pose.pitchDeg, pose.yawDeg, pose.rollDeg);
		const double dx = tx - pose.x, dy = ty - pose.y, dz = tz - pose.z;
		const double depth = dx * a.fx + dy * a.fy + dz * a.fz;
		const double right = dx * a.rx + dy * a.ry + dz * a.rz;
		const double up    = dx * a.ux + dy * a.uy + dz * a.uz;
		out.depth          = static_cast<float>(depth);
		out.inFront        = depth > kNearPlane;

		const double halfW = width * 0.5, halfH = height * 0.5;
		// The direction on the screen, from its centre, in pixels (y down).
		double vx, vy;
		bool   inside = false;
		if (out.inFront)
		{
			const double tanHalf = std::tan(pose.fovDeg * 0.5 * kPi / 180.0);
			const double aspect  = static_cast<double>(width) / static_cast<double>(height);
			vx                   = (right / depth) / tanHalf * halfW;
			vy                   = -(up / depth) / (tanHalf / aspect) * halfH;
			inside               = std::fabs(vx) <= halfW - margin && std::fabs(vy) <= halfH - margin;
		}
		else
		{
			// Behind the camera the division would mirror the point; only its
			// sideways and vertical offsets say which way to turn.
			vx               = right;
			vy               = -up;
			const double len = std::sqrt(vx * vx + vy * vy);
			if (len < 1e-6)
			{
				vx = 0.0;
				vy = 1.0;
			}
		}

		out.arrowRad = static_cast<float>(std::atan2(vy, vx));
		if (inside)
		{
			out.onScreen = true;
			out.x        = static_cast<float>(halfW + vx);
			out.y        = static_cast<float>(halfH + vy);
			return out;
		}

		// Scale the direction until it touches the inset rectangle.
		const double limX = halfW - margin, limY = halfH - margin;
		const double ax = std::fabs(vx), ay = std::fabs(vy);
		double       t;
		if (ax * limY > ay * limX)
			t = limX / ax;
		else
			t = limY / ay;
		out.x = static_cast<float>(halfW + vx * t);
		out.y = static_cast<float>(halfH + vy * t);
		return out;
	}

	// ---- The locator ---------------------------------------------------------------

	/// Smallest Tracker size setting, in percent of the normal locator.
	constexpr int kTrackerPercentMin = 50;
	/// Largest Tracker size setting, in percent.
	constexpr int kTrackerPercentMax = 200;
	/// Tracker size when the setting is not changed, in percent.
	constexpr int kTrackerPercentDefault = 100;

	/// The Tracker size kept within its limits.
	inline int ClampTrackerPercent(int percent)
	{
		return percent < kTrackerPercentMin ? kTrackerPercentMin : percent > kTrackerPercentMax ? kTrackerPercentMax : percent;
	}

	/// The factor the font size is multiplied by before MetricsFor: the one place the Tracker size takes effect, so every part of the
	/// locator and its label scale together.
	inline float TrackerScale(int percent)
	{
		return static_cast<float>(ClampTrackerPercent(percent)) / 100.0f;
	}

	/// Every size of the locator, in pixels, all derived from the font size.
	struct Metrics
	{
		float fontSize       = 0.0f; ///< The size the distance label is drawn at.
		float iconRadius     = 0.0f; ///< Radius of the icon disc.
		float arrowLen       = 0.0f; ///< Tip to base.
		float arrowHalfWidth = 0.0f; ///< Base corner to the axis.
		float gap            = 0.0f; ///< Between arrow, label and icon.
		float edge           = 0.0f; ///< The arrow tip's distance from the screen edge.
		float outline        = 0.0f; ///< Width of the dark outline and the text shadow.
	};

	/// The locator sizes for a font size. Every target gets the same disc.
	inline Metrics MetricsFor(float fontSize)
	{
		Metrics m;
		m.fontSize       = fontSize;
		m.iconRadius     = fontSize * 0.95f * 1.3f;
		m.arrowLen       = fontSize * 0.7f;
		m.arrowHalfWidth = fontSize * 0.4f;
		m.gap            = fontSize * 0.4f;
		m.edge           = fontSize * 0.5f;
		m.outline        = (std::max)(1.0f, fontSize * 0.1f);
		return m;
	}

	/// Where each part of a locator goes, in screen pixels. (dirX, dirY) is the unit vector the arrow points along.
	struct Layout
	{
		bool  valid    = false;
		bool  atTarget = false; ///< The tip sits on the target point (on screen); else on the screen edge.
		float dirX = 0.0f, dirY = 1.0f;
		float tipX = 0.0f, tipY = 0.0f;
		float baseX = 0.0f, baseY = 0.0f;                         ///< Centre of the arrow's base.
		float labelX = 0.0f, labelY = 0.0f;                       ///< Centre of the label; unused when there is no label.
		float iconX = 0.0f, iconY = 0.0f;                         ///< Centre of the icon disc.
		float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f; ///< Bounds of every part, with its outline.
	};

	/// Helpers of Locate.
	namespace detail
	{
		/// Places the parts along the line from the tip back toward the icon (arrow, gap, label, gap, icon) and sets the bounds. A
		/// label with no width or height is left out.
		/// @param dx, dy Unit vector the arrow points along.
		inline void Place(Layout& l, float tipX, float tipY, float dx, float dy, const Metrics& m, float labelW, float labelH)
		{
			l.dirX              = dx;
			l.dirY              = dy;
			l.tipX              = tipX;
			l.tipY              = tipY;
			l.baseX             = tipX - dx * m.arrowLen;
			l.baseY             = tipY - dy * m.arrowLen;
			float      s        = m.arrowLen;
			const bool hasLabel = labelW > 0.0f && labelH > 0.0f;
			if (hasLabel)
			{
				s += m.gap;
				const float ext = labelW * std::fabs(dx) + labelH * std::fabs(dy);
				l.labelX        = tipX - dx * (s + ext * 0.5f);
				l.labelY        = tipY - dy * (s + ext * 0.5f);
				s += ext;
			}
			s += m.gap;
			l.iconX = tipX - dx * (s + m.iconRadius);
			l.iconY = tipY - dy * (s + m.iconRadius);

			const float px = -dy * m.arrowHalfWidth, py = dx * m.arrowHalfWidth;
			float       x0 = (std::min)({ tipX, l.baseX + px, l.baseX - px });
			float       x1 = (std::max)({ tipX, l.baseX + px, l.baseX - px });
			float       y0 = (std::min)({ tipY, l.baseY + py, l.baseY - py });
			float       y1 = (std::max)({ tipY, l.baseY + py, l.baseY - py });
			x0             = (std::min)(x0, l.iconX - m.iconRadius);
			x1             = (std::max)(x1, l.iconX + m.iconRadius);
			y0             = (std::min)(y0, l.iconY - m.iconRadius);
			y1             = (std::max)(y1, l.iconY + m.iconRadius);
			if (hasLabel)
			{
				x0 = (std::min)(x0, l.labelX - labelW * 0.5f);
				x1 = (std::max)(x1, l.labelX + labelW * 0.5f);
				y0 = (std::min)(y0, l.labelY - labelH * 0.5f);
				y1 = (std::max)(y1, l.labelY + labelH * 0.5f);
			}
			l.minX = x0 - m.outline;
			l.maxX = x1 + m.outline;
			l.minY = y0 - m.outline;
			l.maxY = y1 + m.outline;
		}

		/// Whether the layout's bounds are within a screen of this size.
		inline bool Inside(const Layout& l, float width, float height)
		{
			return l.minX >= 0.0f && l.minY >= 0.0f && l.maxX <= width && l.maxY <= height;
		}

		/// Moves every part and the bounds by (dx, dy) pixels.
		inline void Shift(Layout& l, float dx, float dy)
		{
			l.tipX += dx;
			l.tipY += dy;
			l.baseX += dx;
			l.baseY += dy;
			l.labelX += dx;
			l.labelY += dy;
			l.iconX += dx;
			l.iconY += dy;
			l.minX += dx;
			l.maxX += dx;
			l.minY += dy;
			l.maxY += dy;
		}
	}

	/// The locator for a world point.
	///
	/// On screen, the tip is on the target, the arrow points down at it, the label is above the arrow and the icon above the label.
	/// That needs room above and beside the target; with none, the target counts as at the edge.
	///
	/// Off screen, or behind the camera, the tip is where the ray from the screen centre toward the target meets the screen edge (inset
	/// by Metrics::edge), the arrow points out along that ray, and the label and then the icon follow it toward the centre. The group
	/// is moved inside the screen if a corner of it would stick out.
	/// @param labelW, labelH Size of the distance text in pixels; 0 for no label.
	/// @return valid is false when Project gives none.
	inline Layout Locate(const Pose& pose, double tx, double ty, double tz, float width, float height, const Metrics& m, float labelW,
	                     float labelH)
	{
		Layout       l;
		const Result p = Project(pose, tx, ty, tz, width, height, m.edge);
		if (!p.valid) return l;
		l.valid = true;

		if (p.onScreen)
		{
			detail::Place(l, p.x, p.y, 0.0f, 1.0f, m, labelW, labelH);
			if (detail::Inside(l, width, height))
			{
				l.atTarget = true;
				return l;
			}
		}

		const float dx = std::cos(p.arrowRad), dy = std::sin(p.arrowRad);
		float       ax = p.x, ay = p.y;
		if (p.onScreen)
		{
			// On screen but without room for the group: the edge point a target just
			// outside would get.
			const float limX = width * 0.5f - m.edge, limY = height * 0.5f - m.edge;
			const float ex = std::fabs(dx), ey = std::fabs(dy);
			float       t = limX / (ex > 1e-6f ? ex : 1e-6f);
			if (ey > 1e-6f) t = (std::min)(t, limY / ey);
			ax = width * 0.5f + dx * t;
			ay = height * 0.5f + dy * t;
		}
		detail::Place(l, ax, ay, dx, dy, m, labelW, labelH);
		float sx = 0.0f, sy = 0.0f;
		if (l.minX < 0.0f)
			sx = -l.minX;
		else if (l.maxX > width)
			sx = width - l.maxX;
		if (l.minY < 0.0f)
			sy = -l.minY;
		else if (l.maxY > height)
			sy = height - l.maxY;
		if (sx != 0.0f || sy != 0.0f) detail::Shift(l, sx, sy);
		return l;
	}

	/// Writes a distance as "85 m" under a kilometre, "1.2 km" up to ten, then whole kilometres. An unknown (negative or not finite)
	/// distance gives an empty string.
	/// @param buffer Receives the text, truncated to fit; nothing is written when it is null or size is 0.
	inline void FormatDistance(float meters, char* buffer, size_t size)
	{
		if (!buffer || size == 0) return;
		if (!(meters >= 0.0f) || !std::isfinite(meters))
		{
			buffer[0] = '\0';
			return;
		}
		const int whole = static_cast<int>(meters + 0.5f);
		if (whole < 1000)
			std::snprintf(buffer, size, "%d m", whole);
		else if (meters < 9950.0f)
			std::snprintf(buffer, size, "%.1f km", meters / 1000.0f);
		else
			std::snprintf(buffer, size, "%d km", static_cast<int>(meters / 1000.0f + 0.5f));
	}

	/// The first character of a name, what an icon disc shows when the target has no icon: upper-cased when ASCII, and a multi-byte
	/// UTF-8 character whole.
	/// @return Empty when the name is empty or starts with a space or control character.
	inline std::string FirstLetter(const std::string& name)
	{
		if (name.empty()) return std::string();
		const unsigned char c = static_cast<unsigned char>(name[0]);
		if (c <= ' ') return std::string();
		if (c < 0x80) return std::string(1, static_cast<char>((c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c));
		size_t len = 1;
		while (len < 4 && len < name.size() && (static_cast<unsigned char>(name[len]) & 0xC0) == 0x80)
			++len;
		return name.substr(0, len);
	}
}
