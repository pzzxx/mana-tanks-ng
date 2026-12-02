#include "Updater.h"

#include "SKEE.h"
#include "Settings.h"

namespace Updater
{
	namespace
	{
		constexpr const char* MORPH_KEY = "ManaTanks.Scale";

		// The resync interval bounds how long an external morph reset
		// (RaceMenu rebuild, cell change) can go unnoticed. The change
		// threshold that gates redundant applies is user-configurable
		// (Settings::updateThreshold).
		constexpr auto  kResyncInterval = std::chrono::seconds(5);

		// skee64's ApplyBodyMorphs deep-copies every skin partition of every
		// previously-morphed shape, replays all morph deltas per vertex,
		// recalculates normals and re-uploads the vertex buffers — tens of
		// ms on a dense body. Floor the apply interval so rebuilds can
		// never exceed ~10% of the main thread; cheap bodies are unaffected
		// because the floor lands far below the configured interval.
		constexpr float                kRebuildBudgetShare  = 0.1f;
		constexpr std::chrono::milliseconds kMaxApplyInterval{ 1000 };

		// A morph whose effective value is ~0 is cleared rather than set,
		// keeping skee's per-actor morph map free of phantom zero keys.
		constexpr float kMorphEpsilon = 0.0001f;

		SKEE::IBodyMorphInterface*              g_morph = nullptr;
		std::atomic<bool>                       g_skeeOk{ false };
		std::atomic<float>                      g_lastPct{ -1.0f };
		std::atomic<float>                      g_lastInterval{ 0.0f };
		std::atomic<bool>                       g_gameLoaded{ false };
		std::chrono::steady_clock::time_point   g_lastRun{};
		std::chrono::steady_clock::time_point   g_loadedAt{};
		std::chrono::steady_clock::time_point   g_lastResync{};
		std::chrono::steady_clock::time_point   g_lastLog{};
		float                                   g_loggedValue = std::numeric_limits<float>::quiet_NaN();

		// Settings snapshot cached on the game thread; refreshed only when
		// Settings::Generation() changes, keeping the per-frame path free of
		// the settings lock and vector copies.
		Settings::Snapshot                      g_snap;
		std::uint64_t                           g_settingsGen = (std::numeric_limits<std::uint64_t>::max)();

		// Last morph state actually pushed to skee64 — drives change
		// detection so unchanged values cost nothing.
		bool                                    g_appliedValid = false;
		float                                   g_appliedValue = 0.0f;
		std::vector<Settings::MorphEntry>       g_appliedMorphs;

		// EMA of the last apply's wall-time in ms; 0 until the first apply
		// is measured, so the adaptive floor starts out inert. Atomic so the
		// UI thread can show it.
		std::atomic<float>                      g_applyCostMs{ 0.0f };

		// Set while an apply task is queued or running, so a backed-up task
		// queue can't pile up duplicate applies.
		std::atomic<bool>                       g_applyPending{ false };

		bool SameMorphs(const std::vector<Settings::MorphEntry>& a,
		                const std::vector<Settings::MorphEntry>& b)
		{
			if (a.size() != b.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a.size(); ++i) {
				if (a[i].name != b[i].name || a[i].size != b[i].size) {
					return false;
				}
			}
			return true;
		}

		// SKSE loads plugins in reverse alphabetical order, so skee64 is
		// always loaded before ManaTanks and its exchange listener is
		// registered before our plugin load — no retry needed.
		bool AcquireMorph()
		{
			if (!g_morph) {
				g_morph = SKEE::GetBodyMorphInterface();
				if (g_morph) {
					g_skeeOk.store(true);
					logger::info("Acquired SKEE BodyMorph interface v{}", g_morph->GetVersion());
				}
			}
			return g_morph != nullptr;
		}

		// Runs on the main thread via the SKSE task queue. The player update
		// hook fires on a worker thread, where walking the actor's scene graph
		// races the main/render threads and skee defers the GPU partition
		// uploads back into the task queue unmeasured. Applied here instead,
		// the uploads run inline and the measured cost covers the whole
		// rebuild. All applied-state bookkeeping is confined to this thread,
		// so it needs no synchronization.
		void ApplyMorphsTask()
		{
			struct ClearPending
			{
				~ClearPending() { g_applyPending.store(false); }
			} clearPending;

			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->Is3DLoaded() || !AcquireMorph()) {
				return;
			}

			const auto snap = Settings::GetSnapshot();
			if (!snap.enabled || !snap.morphsEnabled || snap.morphs.empty()) {
				return;
			}

			auto* avo = player->AsActorValueOwner();
			const float max = player->GetActorValueMax(snap.power);
			const float cur = avo->GetActorValue(snap.power);
			if (!(max > 0.0f)) {
				return;
			}
			const float pct = cur / max;

			// "Limit by attribute": scale diffs by maxPool/poolMax when the
			// buffed maximum is below the configured Attribute Limit.
			float poolScale = 1.0f;
			if (snap.linkPool && max < snap.poolMax) {
				poolScale = max / snap.poolMax;
			}
			const float attributeScale = snap.dynamicMorphing ? pct : 1.0f;
			const float value = attributeScale * snap.morphMultiplier * poolScale;

			const auto now = std::chrono::steady_clock::now();
			const bool resync = snap.dynamicMorphing && now - g_lastResync >= kResyncInterval;
			if (resync) {
				g_lastResync = now;
			}
			const bool unchanged = snap.dynamicMorphing
			    ? std::abs(value - g_appliedValue) <= snap.updateThreshold
			    : value == g_appliedValue;
			if (!resync && g_appliedValid && SameMorphs(g_appliedMorphs, snap.morphs) && unchanged) {
				return;
			}

			const auto applyStart = std::chrono::steady_clock::now();
			for (const auto& morph : snap.morphs) {
				if (morph.name.empty()) {
					continue;
				}
				const float effective = value * morph.size;
				if (std::abs(effective) < kMorphEpsilon) {
					g_morph->ClearMorph(player, morph.name.c_str(), MORPH_KEY);
				} else {
					g_morph->SetMorph(player, morph.name.c_str(), MORPH_KEY, effective);
				}
			}
			g_morph->ApplyBodyMorphs(player, true);
			const float costMs = std::chrono::duration<float, std::milli>(
			    std::chrono::steady_clock::now() - applyStart).count();
			g_applyCostMs = g_applyCostMs == 0.0f ? costMs
			                                   : g_applyCostMs * 0.6f + costMs * 0.4f;
			g_appliedValid = true;
			g_appliedValue = value;
			g_appliedMorphs = snap.morphs;

			const float logged = std::round(value * 10.0f) / 10.0f;
			const bool  bigJump = std::abs(logged - g_loggedValue) >= 0.5f;
			if (g_loggedValue != logged &&
			    (bigJump || now - g_lastLog >= std::chrono::seconds(1))) {
				g_lastLog = now;
				g_loggedValue = logged;
				logger::info("Apply morphs = {:.3f} (cur {:.1f} / max {:.1f}, poolScale {:.3f}, rebuild {:.3f} ms)",
				             value, cur, max, poolScale, costMs);
			}
		}

		REL::Relocation<void(RE::PlayerCharacter*, float)> s_playerUpdate;

		void UpdatePlayer(RE::PlayerCharacter* a_player, float a_delta)
		{
			s_playerUpdate(a_player, a_delta);
			Tick();
		}
	}

	void Start()
	{
		static std::once_flag once;
		std::call_once(once, [] {
			REL::Relocation<std::uintptr_t> vtbl{ RE::PlayerCharacter::VTABLE[0] };
			s_playerUpdate = vtbl.write_vfunc(0xAD, &UpdatePlayer);
			AcquireMorph();
		});
	}

	void SetGameLoaded(bool a_loaded)
	{
		g_gameLoaded.store(a_loaded);
		g_loadedAt = std::chrono::steady_clock::now();
		g_lastRun = {};
		// Morph keys live on the actor/save — a new game or reload starts
		// from a clean slate, so force the next apply to re-push everything.
		g_appliedValid = false;
		g_appliedMorphs.clear();
		g_appliedValue = 0.0f;
		g_lastResync = {};
	}

	void Tick()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !g_gameLoaded.load()) {
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		if (// Let the save finish settling — RaceMenu rebuilds morph data
		    // during load, and writing morphs mid-rebuild corrupts it.
		    now - g_loadedAt < std::chrono::seconds(1) ||
		    !player->GetParentCell() || !player->Is3DLoaded()) {
			return;
		}

		// Cheap change check: the UI thread bumps the generation on every
		// settings edit, so the per-frame path never takes the settings
		// lock or copies the morph list.
		if (Settings::Generation() != g_settingsGen) {
			g_snap = Settings::GetSnapshot();
			g_settingsGen = Settings::Generation();
		}
		if (!g_snap.enabled) {
			g_lastPct.store(-1.0f);
			return;
		}

		// Actor-value reads are cheap virtual calls — do them every frame so
		// the interval selection below is always current. Gating them behind
		// the apply interval meant a bar that filled and then drained again
		// could freeze the morph for up to maintInterval before the next
		// check. ActorValueOwner sits at a different base offset per runtime
		// (0xB0 SE, 0xB8 AE) — a direct member call applies a compile-time
		// this-adjustment that is wrong on one runtime. AsActorValueOwner()
		// resolves the offset per runtime version.
		// GetClampedActorValue returns the *clamped current* value, not the
		// pool maximum — cur/cur would pin pct at 1.0. GetActorValueMax is the
		// true maximum (permanent + temporary modifiers).
		auto* avo = player->AsActorValueOwner();
		const float max = player->GetActorValueMax(g_snap.power);
		const float cur = avo->GetActorValue(g_snap.power);
		if (!(max > 0.0f)) {
			return;
		}
		const float pct = cur / max;
		g_lastPct.store(pct);

		float interval = g_snap.dynamicMorphing && pct < 1.0f ? g_snap.updateInterval : g_snap.maintInterval;
		if (g_applyCostMs.load() > 0.0f) {
			// Adaptive floor: rebuilds may take at most kRebuildBudgetShare
			// of the main thread, so the minimum spacing is cost/share —
			// capped so morphs can never fall more than kMaxApplyInterval
			// behind.
			const float floorSec = (std::min)(g_applyCostMs.load() / kRebuildBudgetShare,
			                                  static_cast<float>(kMaxApplyInterval.count())) / 1000.0f;
			interval = (std::max)(interval, floorSec);
		}
		g_lastInterval.store(interval);
		if (now - g_lastRun < std::chrono::duration<float>(interval)) {
			return;
		}

		if (!g_snap.morphsEnabled || g_snap.morphs.empty() || !AcquireMorph()) {
			return;
		}

		// Hand the actual apply to a main-thread task — see ApplyMorphsTask.
		// Change detection lives there too: posting the check at every
		// interval is cheap, and the task early-outs without touching skee
		// when the value hasn't moved past the update threshold. If a
		// previous apply is still queued, skip this round without consuming
		// the interval so it retries as soon as the queue drains.
		if (g_applyPending.load()) {
			return;
		}
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			return;
		}
		g_lastRun = now;
		g_applyPending.store(true);
		tasks->AddTask(ApplyMorphsTask);
	}

	void ClearAllMorphs()
	{
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			return;
		}
		tasks->AddTask([] {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !AcquireMorph()) {
				return;
			}
			g_morph->ClearBodyMorphKeys(player, MORPH_KEY);
			g_morph->ApplyBodyMorphs(player, true);
			g_appliedValid = false;
			g_appliedMorphs.clear();
		});
	}

	void ClearMorphs(std::vector<std::string> morphs)
	{
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks || morphs.empty()) {
			return;
		}
		tasks->AddTask([m = std::move(morphs)] {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !AcquireMorph()) {
				return;
			}
			for (const auto& name : m) {
				g_morph->ClearMorph(player, name.c_str(), MORPH_KEY);
			}
			g_morph->ApplyBodyMorphs(player, true);
			g_appliedValid = false;
		});
	}

	bool  SkeeAvailable() { return g_skeeOk.load(); }
	float LastPct() { return g_lastPct.load(); }
	float LastInterval() { return g_lastInterval.load(); }
	float LastCostMs() { return g_applyCostMs.load(); }
}
