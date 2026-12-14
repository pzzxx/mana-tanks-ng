#pragma once

namespace Settings
{
	struct ScaleEntry
	{
		std::string name;
		float       size = 1.0f;
	};

	using MorphEntry = ScaleEntry;
	using BoneEntry  = ScaleEntry;

	struct Snapshot
	{
		bool                    enabled = true;
		bool                    dynamicMorphing = true;
		RE::ActorValue          power = RE::ActorValue::kMagicka;
		float                   updateInterval = 0.25f;
		float                   maintInterval = 5.0f;
		float                   updateThreshold = 0.0015f;
		bool                    linkPool = true;
		float                   poolMax = 1000.0f;
		bool                    morphsEnabled = true;
		float                   morphMultiplier = 1.0f;
		std::vector<MorphEntry> morphs;
		bool                    bonesEnabled = true;
		std::vector<BoneEntry>  bones;
	};

	extern std::mutex             lock;
	extern bool                   enabled;
	extern bool                   dynamicMorphing;
	extern int                    power;  // 1 = Magicka, 2 = Health, 3 = Stamina
	extern float                  updateInterval;
	extern float                  maintInterval;
	extern float                  updateThreshold;  // smallest morph change worth a rebuild
	extern bool                   linkPool;
	extern int                    poolMax;
	extern bool                   morphsEnabled;
	extern float                  morphMultiplier;
	extern std::vector<MorphEntry> morphs;
	extern std::vector<MorphEntry> defaultMorphs;
	extern bool                    bonesEnabled;
	extern std::vector<BoneEntry>  bones;
	extern std::vector<BoneEntry>  defaultBones;
	extern std::string             morphList;  // selected MorphJsons stem; empty = manual entry

	// Call before SKSEPluginLoad finishes (creates the file if absent).
	void Load();

	// Mark the config as modified; the write is flushed on the next
	// FlushIfDue() call once ~0.5s have passed without further edits.
	void MarkDirty();

	// Called once per UI frame — writes pending changes to disk when due.
	void FlushIfDue();

	// Deep copy for the game-thread tick.
	Snapshot GetSnapshot();

	// Monotonic counter bumped on every settings mutation; the game thread
	// compares it against a cached value so its per-frame path never has
	// to take `lock`.
	[[nodiscard]] std::uint64_t Generation();

	[[nodiscard]] constexpr RE::ActorValue PowerToActorValue(int a_power) noexcept
	{
		switch (a_power) {
		case 2:
			return RE::ActorValue::kHealth;
		case 3:
			return RE::ActorValue::kStamina;
		default:
			return RE::ActorValue::kMagicka;
		}
	}
}
