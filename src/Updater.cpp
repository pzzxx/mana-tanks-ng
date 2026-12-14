#include "Updater.h"

#include "BoneLists.h"
#include "SKEE.h"
#include "Settings.h"

namespace Updater
{
	namespace
	{
		constexpr const char* MORPH_KEY = "ManaTanks.Scale";
		constexpr const char* BONE_KEY  = "ManaTanks.BoneScale";

		// The resync interval bounds how long an external morph/transform reset
		// can go unnoticed. The change threshold that gates redundant applies is
		// user-configurable (Settings::updateThreshold).
		constexpr auto kResyncInterval = std::chrono::seconds(5);
		constexpr auto kEquipResyncDelay = std::chrono::milliseconds(250);

		// skee64's ApplyBodyMorphs deep-copies every skin partition of every
		// previously-morphed shape, replays all morph deltas per vertex,
		// recalculates normals and re-uploads the vertex buffers — tens of
		// ms on a dense body. Floor the apply interval so rebuilds can
		// never exceed ~10% of the main thread; cheap bodies are unaffected
		// because the floor lands far below the configured interval.
		constexpr float                     kRebuildBudgetShare = 0.1f;
		constexpr std::chrono::milliseconds kMaxApplyInterval{ 1000 };

		constexpr float kMorphEpsilon = 0.0001f;
		constexpr float kBoneEpsilon  = 0.0001f;

		std::atomic<SKEE::IBodyMorphInterface*>        g_morph{ nullptr };
		std::atomic<SKEE::INiTransformInterface*>      g_transform{ nullptr };
		std::atomic<SKEE::Legacy::INiTransformInterface*> g_transformLegacy{ nullptr };
		std::atomic<bool>                              g_transformUnsupported{ false };
		std::atomic<bool>                              g_skeeOk{ false };
		std::atomic<bool>                              g_boneSkeeOk{ false };
		std::atomic<float>                             g_lastPct{ -1.0f };
		std::atomic<float>                             g_lastInterval{ 0.0f };
		std::atomic<bool>                              g_gameLoaded{ false };
		std::atomic<std::uint64_t>                     g_loadGeneration{ 0 };
		std::atomic<std::uint64_t>                     g_cleanupDoneGeneration{ 0 };
		std::atomic<bool>                              g_cleanupTaskPending{ false };
		std::atomic<std::int64_t>                      g_nextCleanupRetryNs{ 0 };
		std::atomic<std::uint32_t>                     g_cleanupAttempts{ 0 };
		std::atomic<std::int64_t>                      g_lastRunNs{ 0 };
		std::atomic<std::int64_t>                      g_loadedAtNs{ 0 };
		std::atomic<std::int64_t>                      g_lastResyncNs{ 0 };
		std::atomic<std::int64_t>                      g_equipmentResyncAtNs{ 0 };
		std::atomic<bool>                              g_forcedBoneResync{ false };
		std::chrono::steady_clock::time_point          g_lastLog{};
		std::mutex                                     g_acquireMutex;
		float                                          g_loggedValue = std::numeric_limits<float>::quiet_NaN();

		// Settings snapshot cached on the game thread; refreshed only when
		// Settings::Generation() changes, keeping the per-frame path free of
		// the settings lock and vector copies.
		Settings::Snapshot g_snap;
		std::uint64_t      g_settingsGen = (std::numeric_limits<std::uint64_t>::max)();

		// Last state actually pushed to skee64. These are only mutated by game
		// task-queue callbacks, so cleanup and apply tasks cannot race them.
		bool                              g_appliedMorphsValid = false;
		float                             g_appliedMorphValue = 0.0f;
		std::uint64_t                     g_appliedMorphLoadGen = 0;
		std::vector<Settings::MorphEntry> g_appliedMorphs;
		bool                              g_appliedBonesValid = false;
		float                             g_appliedBoneProgress = 0.0f;
		std::uint64_t                     g_appliedBoneLoadGen = 0;
		std::vector<Settings::BoneEntry>  g_appliedBones;

		// EMA of the last apply's wall-time in ms; 0 until the first apply
		// is measured, so the adaptive floor starts out inert. Atomic so the
		// UI thread can show it.
		std::atomic<float> g_applyCostMs{ 0.0f };

		// Set while an apply task is queued or running, so a backed-up task
		// queue can't pile up duplicate applies.
		std::atomic<bool> g_applyPending{ false };

		struct SkeeInterfaces
		{
			SKEE::IBodyMorphInterface*              morph = nullptr;
			SKEE::INiTransformInterface*            transform = nullptr;
			SKEE::Legacy::INiTransformInterface*    transformLegacy = nullptr;
		};

		std::int64_t NowNs()
		{
			return std::chrono::duration_cast<std::chrono::nanoseconds>(
			    std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		class EquipEventSink final : public RE::BSTEventSink<RE::TESEquipEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(
			    const RE::TESEquipEvent* event,
			    RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!event || event->actor.get() != player || !g_gameLoaded.load()) {
					return RE::BSEventNotifyControl::kContinue;
				}

				// Any armor swap can replace the separate slot-52 genitals armor.
				if (!RE::TESForm::LookupByID<RE::TESObjectARMO>(event->baseObject)) {
					return RE::BSEventNotifyControl::kContinue;
				}

				g_equipmentResyncAtNs.store(NowNs() +
				    std::chrono::duration_cast<std::chrono::nanoseconds>(kEquipResyncDelay).count());
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		EquipEventSink g_equipEventSink;

		SkeeInterfaces CurrentInterfaces()
		{
			return { g_morph.load(), g_transform.load(), g_transformLegacy.load() };
		}

		bool SameFloat(float a, float b)
		{
			return a == b || (std::isnan(a) && std::isnan(b));
		}

		bool SameScaleEntries(const std::vector<Settings::ScaleEntry>& a,
		                      const std::vector<Settings::ScaleEntry>& b)
		{
			if (a.size() != b.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a.size(); ++i) {
				if (a[i].name != b[i].name || !SameFloat(a[i].size, b[i].size)) {
					return false;
				}
			}
			return true;
		}

		bool TransformReady()
		{
			return g_transform.load() != nullptr || g_transformLegacy.load() != nullptr;
		}

		// Plugin load ordering is not deterministic, especially with the old
		// SKSE ABI used by pre-AE RaceMenu. Query missing interfaces lazily and
		// independently so one absent interface never disables the other.
		SkeeInterfaces AcquireSkee()
		{
			std::lock_guard acquireLock(g_acquireMutex);
			const bool needMorph = g_morph.load() == nullptr;
			const bool needTransform = !TransformReady() && !g_transformUnsupported.load();
			if (!needMorph && !needTransform) {
				return CurrentInterfaces();
			}

			auto* map = SKEE::GetInterfaceMap();
			if (!map) {
				return CurrentInterfaces();
			}

			if (needMorph) {
				if (auto* morphBase = map->QueryInterface("BodyMorph")) {
					const auto version = morphBase->GetVersion();
					g_morph.store(static_cast<SKEE::IBodyMorphInterface*>(morphBase));
					g_skeeOk.store(true);
					logger::info("Acquired SKEE BodyMorph interface v{}", version);
				}
			}

			if (needTransform) {
				if (auto* transformBase = map->QueryInterface("NiTransform")) {
					const auto version = transformBase->GetVersion();
					if (version >= 3) {
						g_transform.store(static_cast<SKEE::INiTransformInterface*>(transformBase));
						g_boneSkeeOk.store(true);
						logger::info("Acquired SKEE NiTransform interface v{}", version);
					} else if (version == 1 || version == 2) {
						g_transformLegacy.store(reinterpret_cast<SKEE::Legacy::INiTransformInterface*>(transformBase));
						g_boneSkeeOk.store(true);
						logger::info("Acquired SKEE NiTransform interface v{} using the legacy ABI", version);
					} else {
						g_transformUnsupported.store(true);
						logger::error("Unsupported SKEE NiTransform interface v{}; bone scaling disabled", version);
					}
				}
			}

			return CurrentInterfaces();
		}

		bool AcquireMorph()
		{
			return AcquireSkee().morph != nullptr;
		}

		bool AcquireTransform()
		{
			const auto interfaces = AcquireSkee();
			return interfaces.transform != nullptr || interfaces.transformLegacy != nullptr;
		}

		bool PlayerIsFemale(RE::PlayerCharacter* player)
		{
			auto* base = player ? player->GetActorBase() : nullptr;
			return base && base->GetSex() == RE::SEX::kFemale;
		}

		void RefreshNode(RE::TESObjectREFR* actor, bool firstPerson, bool female, const char* node)
		{
			if (auto* modern = g_transform.load()) {
				modern->UpdateNodeTransforms(actor, firstPerson, female, node);
				return;
			}
			if (auto* legacy = g_transformLegacy.load()) {
				legacy->UpdateNodeTransforms(actor, firstPerson, female, SKEE::Legacy::FixedString(node));
			}
		}

		bool DropNodeScale(RE::TESObjectREFR* actor, bool firstPerson, bool female, const char* node)
		{
			bool removed = false;
			if (auto* modern = g_transform.load()) {
				removed = modern->RemoveNodeTransformScale(actor, firstPerson, female, node, BONE_KEY);
			} else if (auto* legacy = g_transformLegacy.load()) {
				removed = legacy->RemoveNodeTransformComponent(
				    actor, firstPerson, female,
				    SKEE::Legacy::FixedString(node), SKEE::Legacy::FixedString(BONE_KEY),
				    SKEE::Legacy::OverrideVariant::kParam_NodeTransformScale, 0);
			}
			if (removed) {
				RefreshNode(actor, firstPerson, female, node);
			}
			return removed;
		}

		void PushNodeScale(RE::TESObjectREFR* actor, bool firstPerson, bool female, const char* node, float scale)
		{
			if (auto* modern = g_transform.load()) {
				modern->AddNodeTransformScale(actor, firstPerson, female, node, BONE_KEY, scale);
			} else if (auto* legacy = g_transformLegacy.load()) {
				SKEE::Legacy::OverrideVariant value;
				value.SetFloat(SKEE::Legacy::OverrideVariant::kParam_NodeTransformScale, 0, scale);
				legacy->AddNodeTransform(
				    actor, firstPerson, female,
				    SKEE::Legacy::FixedString(node), SKEE::Legacy::FixedString(BONE_KEY), value);
			} else {
				return;
			}
			RefreshNode(actor, firstPerson, female, node);
		}

		void SetBoneScale(RE::TESObjectREFR* actor, const char* node, float scale)
		{
			const bool female = PlayerIsFemale(static_cast<RE::PlayerCharacter*>(actor));
			for (const bool firstPerson : { false, true }) {
				if (std::abs(scale - 1.0f) < kBoneEpsilon) {
					DropNodeScale(actor, firstPerson, female, node);
				} else {
					PushNodeScale(actor, firstPerson, female, node, scale);
				}
			}
		}

		void DropBoneScaleBothViews(RE::TESObjectREFR* actor, const char* node)
		{
			const bool female = PlayerIsFemale(static_cast<RE::PlayerCharacter*>(actor));
			for (const bool firstPerson : { false, true }) {
				DropNodeScale(actor, firstPerson, female, node);
			}
		}

		void InvalidateAppliedMorphs()
		{
			g_appliedMorphsValid = false;
			g_appliedMorphValue = 0.0f;
			g_appliedMorphLoadGen = 0;
			g_appliedMorphs.clear();
		}

		void InvalidateAppliedBones()
		{
			g_appliedBonesValid = false;
			g_appliedBoneProgress = 0.0f;
			g_appliedBoneLoadGen = 0;
			g_appliedBones.clear();
		}

		bool ClearOwnedMorphs(RE::PlayerCharacter* player)
		{
			if (!AcquireMorph()) {
				return false;
			}
			g_morph.load()->ClearBodyMorphKeys(player, MORPH_KEY);
			g_morph.load()->ApplyBodyMorphs(player, true);
			InvalidateAppliedMorphs();
			return true;
		}

		bool ClearBoneNames(RE::PlayerCharacter* player, const std::vector<std::string>& bones)
		{
			if (!AcquireTransform()) {
				return false;
			}
			for (const auto& bone : bones) {
				if (!bone.empty()) {
					DropBoneScaleBothViews(player, bone.c_str());
				}
			}
			InvalidateAppliedBones();
			return true;
		}

		std::vector<std::string> AllOwnedBoneNames()
		{
			std::vector<std::string> names;
			names.reserve(BoneLists::Entries.size() + g_appliedBones.size());
			for (const auto& entry : BoneLists::Entries) {
				names.emplace_back(entry.morph);
			}
			for (const auto& entry : g_appliedBones) {
				names.push_back(entry.name);
			}

			// The cleanup task runs outside the settings lock, so take a fresh
			// snapshot for current config rows rather than relying on the cache.
			const auto snap = Settings::GetSnapshot();
			for (const auto& entry : snap.bones) {
				names.push_back(entry.name);
			}

			std::sort(names.begin(), names.end());
			names.erase(std::unique(names.begin(), names.end()), names.end());
			return names;
		}

		bool ClearAllBoneOverrides(RE::PlayerCharacter* player)
		{
			if (!AcquireTransform()) {
				return false;
			}
			return ClearBoneNames(player, AllOwnedBoneNames());
		}

		bool QueueLoadCleanup(std::uint64_t generation, bool clearMorphs, bool clearBones)
		{
			auto* tasks = SKSE::GetTaskInterface();
			if (!tasks || (!clearMorphs && !clearBones)) {
				return false;
			}

			g_cleanupTaskPending.store(true);
			tasks->AddTask([generation, clearMorphs, clearBones] {
				struct ClearPending
				{
					~ClearPending() { g_cleanupTaskPending.store(false); }
				} clearPending;

				auto* player = RE::PlayerCharacter::GetSingleton();
				bool  morphsComplete = true;
				bool  bonesComplete = true;
				if (player && clearMorphs) {
					morphsComplete = ClearOwnedMorphs(player);
				}
				if (player && clearBones) {
					bonesComplete = ClearAllBoneOverrides(player);
				}
				const bool complete = player && morphsComplete && bonesComplete;

				if (complete) {
					g_cleanupDoneGeneration.store(generation);
				} else {
					constexpr std::uint32_t maxAttempts = 10;
					const auto attempt = g_cleanupAttempts.fetch_add(1) + 1;
					if (attempt >= maxAttempts) {
						logger::warn("Load cleanup could not acquire the required SKEE interface after {} attempts; giving up for this load", attempt);
						g_cleanupDoneGeneration.store(generation);
					} else {
						constexpr auto retryDelay = std::chrono::seconds(1);
						g_nextCleanupRetryNs.store(NowNs() +
						    std::chrono::duration_cast<std::chrono::nanoseconds>(retryDelay).count());
					}
				}
			});
			return true;
		}

		// Runs on the main thread via the SKSE task queue. All applied-state
		// bookkeeping is confined to this thread, so it needs no synchronization.
		void ApplyScalingTask()
		{
			struct ClearPending
			{
				~ClearPending() { g_applyPending.store(false); }
			} clearPending;

			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->Is3DLoaded()) {
				return;
			}
			const auto interfaces = AcquireSkee();

			const auto snap = Settings::GetSnapshot();
			const bool morphsWanted = snap.enabled && snap.morphsEnabled && !snap.morphs.empty();
			const bool bonesWanted = snap.enabled && snap.bonesEnabled && !snap.bones.empty();
			if (!morphsWanted && !bonesWanted) {
				return;
			}

			auto* avo = player->AsActorValueOwner();
			const float max = player->GetActorValueMax(snap.power);
			const float cur = avo->GetActorValue(snap.power);
			if (!(max > 0.0f)) {
				return;
			}
			const float pct = cur / max;

			float poolScale = 1.0f;
			if (snap.linkPool && max < snap.poolMax) {
				poolScale = max / snap.poolMax;
			}
			const float attributeScale = snap.dynamicMorphing ? pct : 1.0f;
			const float morphValue = attributeScale * snap.morphMultiplier * poolScale;
			const float boneProgress = std::clamp(attributeScale * poolScale, 0.0f, 1.0f);

			const auto now = std::chrono::steady_clock::now();
			const auto nowNs = NowNs();
			const bool periodicResync = snap.dynamicMorphing &&
			    nowNs - g_lastResyncNs.load() >= std::chrono::duration_cast<std::chrono::nanoseconds>(kResyncInterval).count();
			if (periodicResync) {
				g_lastResyncNs.store(nowNs);
			}
			const bool forcedBoneResync =
			    (interfaces.transform || interfaces.transformLegacy) &&
			    g_forcedBoneResync.exchange(false);
			const auto loadGen = g_loadGeneration.load();

			auto* morph = interfaces.morph;
			bool      applyMorphs = false;
			if (morphsWanted && morph) {
				const bool unchanged = snap.dynamicMorphing
				    ? std::abs(morphValue - g_appliedMorphValue) <= snap.updateThreshold
				    : morphValue == g_appliedMorphValue;
				applyMorphs = periodicResync || !g_appliedMorphsValid || g_appliedMorphLoadGen != loadGen ||
				    !SameScaleEntries(g_appliedMorphs, snap.morphs) || !unchanged;
			}

			bool applyBones = false;
			if (bonesWanted && (interfaces.transform || interfaces.transformLegacy)) {
				const bool unchanged = snap.dynamicMorphing
				    ? std::abs(boneProgress - g_appliedBoneProgress) <= snap.updateThreshold
				    : boneProgress == g_appliedBoneProgress;
				applyBones = periodicResync || forcedBoneResync || !g_appliedBonesValid || g_appliedBoneLoadGen != loadGen ||
				    !SameScaleEntries(g_appliedBones, snap.bones) || !unchanged;
			}

			if (!applyMorphs && !applyBones) {
				return;
			}

			const auto applyStart = std::chrono::steady_clock::now();
			if (applyMorphs) {
				for (const auto& entry : snap.morphs) {
					if (entry.name.empty()) {
						continue;
					}
					const float effective = morphValue * entry.size;
					if (std::abs(effective) < kMorphEpsilon) {
						morph->ClearMorph(player, entry.name.c_str(), MORPH_KEY);
					} else {
						morph->SetMorph(player, entry.name.c_str(), MORPH_KEY, effective);
					}
				}
				morph->ApplyBodyMorphs(player, true);
				g_appliedMorphsValid = true;
				g_appliedMorphValue = morphValue;
				g_appliedMorphLoadGen = loadGen;
				g_appliedMorphs = snap.morphs;
			}

			if (applyBones) {
				for (const auto& entry : snap.bones) {
					if (entry.name.empty()) {
						continue;
					}
					float target = std::isfinite(entry.size) ? std::clamp(entry.size, 0.01f, 10.0f) : 1.0f;
					float scale = 1.0f + boneProgress * (target - 1.0f);
					scale = std::isfinite(scale) ? std::clamp(scale, 0.01f, 10.0f) : 1.0f;
					SetBoneScale(player, entry.name.c_str(), scale);
				}
				g_appliedBonesValid = true;
				g_appliedBoneProgress = boneProgress;
				g_appliedBoneLoadGen = loadGen;
				g_appliedBones = snap.bones;
			}

			const float costMs = std::chrono::duration<float, std::milli>(
			    std::chrono::steady_clock::now() - applyStart).count();
			g_applyCostMs = g_applyCostMs == 0.0f ? costMs
			                                   : g_applyCostMs * 0.6f + costMs * 0.4f;

			const float logged = std::round(morphValue * 10.0f) / 10.0f;
			const bool  bigJump = std::abs(logged - g_loggedValue) >= 0.5f;
			if (g_loggedValue != logged &&
			    (bigJump || now - g_lastLog >= std::chrono::seconds(1))) {
				g_lastLog = now;
				g_loggedValue = logged;
				logger::info("Apply scaling morph {:.3f}, bones {} at {:.3f} (cur {:.1f} / max {:.1f}, poolScale {:.3f}, cost {:.3f} ms)",
				             morphValue, applyBones ? snap.bones.size() : 0, boneProgress, cur, max, poolScale, costMs);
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
			AcquireSkee();
			if (auto* source = RE::ScriptEventSourceHolder::GetSingleton()) {
				source->AddEventSink<RE::TESEquipEvent>(&g_equipEventSink);
			}
		});
	}

	void SetGameLoaded(bool a_loaded)
	{
		g_gameLoaded.store(a_loaded);
		g_loadedAtNs.store(NowNs());
		g_lastRunNs.store(0);
		g_lastResyncNs.store(0);
		g_equipmentResyncAtNs.store(0);
		g_forcedBoneResync.store(false);
		if (a_loaded) {
			const auto generation = g_loadGeneration.fetch_add(1) + 1;
			g_cleanupDoneGeneration.store(0);
			g_nextCleanupRetryNs.store(0);
			g_cleanupAttempts.store(0);
			g_lastPct.store(-1.0f);
			logger::debug("Game load generation {}", generation);
		}
	}

	void Tick()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !g_gameLoaded.load()) {
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		const auto nowNs = NowNs();
		if (// Let the save finish settling — RaceMenu rebuilds morph data
		    // during load, and writing morphs mid-rebuild corrupts it.
		    nowNs - g_loadedAtNs.load() < std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::seconds(1)).count() ||
		    !player->GetParentCell() || !player->Is3DLoaded()) {
			return;
		}

		// Cheap change check: the UI thread bumps the generation on every
		// settings edit, so the per-frame path never takes the settings
		// lock or copies the row lists.
		const auto generationBeforeSnapshot = Settings::Generation();
		if (generationBeforeSnapshot != g_settingsGen) {
			g_snap = Settings::GetSnapshot();
			// Store the pre-copy generation. If an edit lands during the copy, the
			// current generation still differs next frame and causes one extra refresh.
			g_settingsGen = generationBeforeSnapshot;
		}

		// NiTransform and body-morph registrations are serialized in RaceMenu's
		// co-save. If a switch was already off when the save loaded, normal apply
		// logic correctly writes nothing but also cannot remove the restored
		// registrations; enforce that invariant once after each load settles.
		const auto loadGen = g_loadGeneration.load();
		if (loadGen != 0 && g_cleanupDoneGeneration.load() != loadGen &&
		    !g_cleanupTaskPending.load() && nowNs >= g_nextCleanupRetryNs.load()) {
			const bool clearMorphs = !g_snap.enabled || !g_snap.morphsEnabled;
			const bool clearBones = !g_snap.enabled || !g_snap.bonesEnabled;
			if (!clearMorphs && !clearBones) {
				g_cleanupDoneGeneration.store(loadGen);
			} else {
				QueueLoadCleanup(loadGen, clearMorphs, clearBones);
			}
		}

		auto equipmentDueNs = g_equipmentResyncAtNs.load();
		bool equipmentResyncDue = equipmentDueNs != 0 && nowNs >= equipmentDueNs;
		if (equipmentResyncDue &&
		    (!g_snap.enabled || !g_snap.bonesEnabled || g_snap.bones.empty())) {
			if (g_equipmentResyncAtNs.compare_exchange_strong(equipmentDueNs, 0)) {
				g_forcedBoneResync.store(false);
				const bool queued = !g_snap.enabled ? ClearAllScaling() : ClearAllBones();
				if (!queued) {
					g_equipmentResyncAtNs.store(nowNs +
					    std::chrono::duration_cast<std::chrono::nanoseconds>(kEquipResyncDelay).count());
				}
			}
			equipmentResyncDue = false;
		}

		if (!g_snap.enabled) {
			g_lastPct.store(-1.0f);
			return;
		}

		// Actor-value reads are cheap virtual calls — do them every frame so
		// the interval selection below is always current. AsActorValueOwner()
		// resolves the runtime-specific base offset; GetActorValueMax is the
		// true maximum (permanent + temporary modifiers).
		auto* avo = player->AsActorValueOwner();
		const float max = player->GetActorValueMax(g_snap.power);
		const float cur = avo->GetActorValue(g_snap.power);
		if (!(max > 0.0f)) {
			return;
		}
		const float pct = cur / max;
		g_lastPct.store(pct);

		const bool useUpdateInterval = g_snap.dynamicMorphing && pct < 1.0f;
		float       interval = useUpdateInterval ? g_snap.updateInterval : g_snap.maintInterval;
		if (!std::isfinite(interval) || interval <= 0.0f) {
			interval = useUpdateInterval ? 0.25f : 5.0f;
		}
		constexpr float kMaxConfiguredInterval = 60.0f;
		interval = (std::min)(interval, kMaxConfiguredInterval);
		if (g_applyCostMs.load() > 0.0f) {
			const float floorSec = (std::min)(g_applyCostMs.load() / kRebuildBudgetShare,
			                                  static_cast<float>(kMaxApplyInterval.count())) / 1000.0f;
			interval = (std::max)(interval, floorSec);
		}
		g_lastInterval.store(interval);
		const auto intervalNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
		    std::chrono::duration<float>(interval)).count();
		if (!equipmentResyncDue && !g_forcedBoneResync.load() &&
		    nowNs - g_lastRunNs.load() < intervalNs) {
			return;
		}

		const bool morphsWanted = g_snap.morphsEnabled && !g_snap.morphs.empty();
		const bool bonesWanted = g_snap.bonesEnabled && !g_snap.bones.empty();
		if (!bonesWanted) {
			g_forcedBoneResync.store(false);
		}
		if (!morphsWanted && !bonesWanted) {
			return;
		}

		const auto interfaces = AcquireSkee();
		const bool canApplyMorphs = morphsWanted && interfaces.morph != nullptr;
		const bool canApplyBones = bonesWanted &&
		    (interfaces.transform != nullptr || interfaces.transformLegacy != nullptr);
		if (equipmentResyncDue) {
			if (canApplyBones) {
				if (g_equipmentResyncAtNs.compare_exchange_strong(equipmentDueNs, 0)) {
					g_forcedBoneResync.store(true);
				}
			} else {
				const auto nextRetry = g_transformUnsupported.load() ? 0 :
				    nowNs + std::chrono::duration_cast<std::chrono::nanoseconds>(kEquipResyncDelay).count();
				g_equipmentResyncAtNs.compare_exchange_strong(equipmentDueNs, nextRetry);
			}
		}
		if (!canApplyMorphs && !canApplyBones) {
			return;
		}

		// Hand the actual apply to a main-thread task. Change detection lives
		// there too: posting the check at every interval is cheap, and the task
		// early-outs without touching skee when neither output needs rebuilding.
		if (g_applyPending.load()) {
			return;
		}
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			return;
		}
		g_lastRunNs.store(nowNs);
		g_applyPending.store(true);
		tasks->AddTask(ApplyScalingTask);
	}

	bool ClearAllMorphs()
	{
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			return false;
		}
		tasks->AddTask([] {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (player) {
				ClearOwnedMorphs(player);
			}
		});
		return true;
	}

	bool ClearMorphs(std::vector<std::string> morphs)
	{
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks || morphs.empty()) {
			return false;
		}
		tasks->AddTask([m = std::move(morphs)] {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !AcquireMorph()) {
				return;
			}
			for (const auto& name : m) {
				g_morph.load()->ClearMorph(player, name.c_str(), MORPH_KEY);
			}
			g_morph.load()->ApplyBodyMorphs(player, true);
			InvalidateAppliedMorphs();
		});
		return true;
	}

	bool ClearAllBones()
	{
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			return false;
		}
		tasks->AddTask([] {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (player) {
				ClearAllBoneOverrides(player);
			}
		});
		return true;
	}

	bool ClearBones(std::vector<std::string> bones)
	{
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks || bones.empty()) {
			return false;
		}
		tasks->AddTask([b = std::move(bones)] {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (player) {
				ClearBoneNames(player, b);
			}
		});
		return true;
	}

	bool ClearAllScaling()
	{
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			return false;
		}
		tasks->AddTask([] {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return;
			}
			ClearOwnedMorphs(player);
			ClearAllBoneOverrides(player);
		});
		return true;
	}

	bool  SkeeAvailable() { return g_skeeOk.load(); }
	bool  BoneScalingAvailable() { return g_boneSkeeOk.load(); }
	float LastPct() { return g_lastPct.load(); }
	float LastInterval() { return g_lastInterval.load(); }
	float LastCostMs() { return g_applyCostMs.load(); }
}
