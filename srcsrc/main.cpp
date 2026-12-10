// GD Boost: lossless performance tweaks + a frame profiler.
// Rules of this mod: no physics changes, no timing changes, no visual changes.

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/CCParticleSystem.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>

using namespace geode::prelude;

namespace {
	using Clock = std::chrono::steady_clock;

	// Cached settings. Read once per second instead of every frame.
	std::atomic<bool> g_skipHiddenParticles{true};
	std::atomic<bool> g_profiler{false};
	std::atomic<int> g_profilerInterval{5};
	Clock::time_point g_lastConfigRefresh{};

	void refreshConfig() {
		auto* mod = Mod::get();
		g_skipHiddenParticles = mod->getSettingValue<bool>("skip-hidden-particles");
		g_profiler = mod->getSettingValue<bool>("profiler-enabled");
		g_profilerInterval = static_cast<int>(mod->getSettingValue<int64_t>("profiler-interval"));
	}

	double toMs(Clock::duration d) {
		return std::chrono::duration<double, std::milli>(d).count();
	}

	// ---------- Profiler ----------
	struct Profiler {
		bool active = false;
		Clock::time_point windowStart{};
		Clock::time_point lastFrameStart{};
		int frames = 0;
		int slowFrames = 0;
		double periodSumMs = 0.0;
		double logicSumMs = 0.0;
		double worstMs = 0.0;

		void clear() {
			frames = 0;
			slowFrames = 0;
			periodSumMs = 0.0;
			logicSumMs = 0.0;
			worstMs = 0.0;
		}
	};
	Profiler g_prof;

	// t0 = start of this frame's game update, t1 = end of it.
	void profileFrame(Clock::time_point t0, Clock::time_point t1) {
		auto& p = g_prof;
		if (!p.active) {
			p.active = true;
			p.windowStart = t0;
			p.lastFrameStart = t0;
			p.clear();
			return;
		}

		double periodMs = toMs(t0 - p.lastFrameStart);
		p.lastFrameStart = t0;

		// Pause menu, loading, app switch: not a real frame, ignore it.
		if (periodMs > 1000.0) {
			p.windowStart = t0;
			p.clear();
			return;
		}

		p.frames++;
		p.periodSumMs += periodMs;
		p.logicSumMs += toMs(t1 - t0);
		p.worstMs = std::max(p.worstMs, periodMs);
		if (periodMs > 33.4) p.slowFrames++;

		if (p.frames > 0 && toMs(t1 - p.windowStart) >= g_profilerInterval.load() * 1000.0) {
			double avgMs = p.periodSumMs / p.frames;
			double logicMs = p.logicSumMs / p.frames;
			double logicPct = avgMs > 0.0 ? (logicMs / avgMs) * 100.0 : 0.0;

			log::info(
				"[GD Boost] {:.1f} FPS | frame avg {:.2f} ms, worst {:.2f} ms | "
				"game logic {:.2f} ms ({:.0f}% of frame) | slow frames (>33 ms): {}/{}",
				1000.0 / std::max(avgMs, 0.001), avgMs, p.worstMs,
				logicMs, logicPct, p.slowFrames, p.frames
			);

			p.windowStart = t1;
			p.clear();
		}
	}

	// ---------- Particles ----------
	bool isShownInTree(CCNode* node) {
		for (; node; node = node->getParent()) {
			if (!node->isVisible()) return false;
		}
		return true;
	}
}

$on_mod(Loaded) {
	refreshConfig();
}

// Measures the cost of the game's own logic per frame. Does not alter it.
class $modify(FBBaseGameLayer, GJBaseGameLayer) {
	void update(float dt) {
		auto t0 = Clock::now();
		if (t0 - g_lastConfigRefresh > std::chrono::seconds(1)) {
			g_lastConfigRefresh = t0;
			refreshConfig();
		}

		GJBaseGameLayer::update(dt);

		if (!g_profiler.load()) {
			g_prof.active = false;
			return;
		}
		profileFrame(t0, Clock::now());
	}
};

// Particles are cosmetic. If a system is hidden (culled), nobody can see it,
// so we skip its per-frame simulation. If nothing marks it hidden, this does nothing.
class $modify(FBParticleSystem, CCParticleSystem) {
	void update(float dt) {
		if (g_skipHiddenParticles.load() && PlayLayer::get() && !isShownInTree(this)) {
			return;
		}
		CCParticleSystem::update(dt);
	}
};
