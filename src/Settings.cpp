#include "Settings.h"

#include <cctype>

namespace Settings
{
	std::mutex              lock;
	bool                    enabled = true;
	bool                    dynamicMorphing = true;
	int                     power = 1;
	float                   updateInterval = 0.25f;
	float                   maintInterval = 5.0f;
	float                   updateThreshold = 0.0015f;
	bool                    linkPool = true;
	int                     poolMax = 1000;
	bool                    morphsEnabled = true;
	float                   morphMultiplier = 1.0f;
	std::vector<MorphEntry> morphs;
	std::vector<MorphEntry> defaultMorphs;
	bool                    bonesEnabled = true;
	std::vector<BoneEntry>  bones;
	std::vector<BoneEntry>  defaultBones;
	std::string             morphList;

	namespace
	{
		std::atomic<bool>                     dirty{ false };
		std::atomic<std::uint64_t>            generation{ 0 };
		std::chrono::steady_clock::time_point lastEdit;

		std::filesystem::path ConfigPath()
		{
			return std::filesystem::path("Data") / "SKSE" / "Plugins" / "ManaTanks.json";
		}

		// Rounds to 2 decimals in double precision — floats like 0.4f serialize
		// as 0.4000000059604645 otherwise, which is unreadable in the config.
		double Round2(float v)
		{
			return std::round(static_cast<double>(v) * 100.0) / 100.0;
		}

		double Round4(float v)
		{
			return std::round(static_cast<double>(v) * 10000.0) / 10000.0;
		}

		// Caller must hold `lock`.
		void SaveUnlocked()
		{
			nlohmann::json j;
			j["enabled"] = enabled;
			j["dynamicMorphing"] = dynamicMorphing;
			j["power"] = power;
			j["updateInterval"] = Round2(updateInterval);
			j["maintInterval"] = Round2(maintInterval);
			j["updateThreshold"] = Round4(updateThreshold);
			j["linkPool"] = linkPool;
			j["poolMax"] = poolMax;
			j["morphList"] = morphList;

			auto& ms = j["morphSizes"];
			ms["enabled"] = morphsEnabled;
			ms["multiplier"] = Round2(morphMultiplier);
			ms["morphs"] = nlohmann::json::array();
			for (const auto& m : morphs) {
				ms["morphs"].push_back({ { "name", m.name }, { "size", Round2(m.size) } });
			}

			auto& bs = j["boneSizes"];
			bs["enabled"] = bonesEnabled;
			bs["bones"] = nlohmann::json::array();
			for (const auto& b : bones) {
				bs["bones"].push_back({ { "name", b.name }, { "scale", Round2(b.size) } });
			}

			const auto     path = ConfigPath();
			std::error_code ec;
			std::filesystem::create_directories(path.parent_path(), ec);
			std::ofstream file(path, std::ios::trunc);
			if (!file) {
				logger::error("Failed to write {}", path.generic_string());
				return;
			}
			file << j.dump(4);
		}

		void LoadMorphs()
		{
			const auto path = ConfigPath();
			if (!std::filesystem::exists(path)) {
				logger::info("No config file found, writing defaults to {}", path.generic_string());
				return;
			}

			try {
				std::ifstream file(path);
				const auto    j = nlohmann::json::parse(file);

				enabled = j.value("enabled", enabled);
				dynamicMorphing = j.value("dynamicMorphing", dynamicMorphing);
				power = j.value("power", power);
				updateInterval = j.value("updateInterval", updateInterval);
				maintInterval = j.value("maintInterval", maintInterval);
				updateThreshold = j.value("updateThreshold", updateThreshold);
				linkPool = j.value("linkPool", linkPool);
				poolMax = j.value("poolMax", poolMax);
				morphList = j.value("morphList", morphList);
				if (morphList.size() > 5) {
					std::string ext = morphList.substr(morphList.size() - 5);
					for (auto& c : ext) {
						c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
					}
					if (ext == ".json") {
						morphList.resize(morphList.size() - 5);
					}
				}

				if (j.contains("morphSizes") && j["morphSizes"].is_object()) {
					const auto& ms = j["morphSizes"];
					morphsEnabled = ms.value("enabled", morphsEnabled);
					morphMultiplier = ms.value("multiplier", morphMultiplier);
					if (ms.contains("morphs") && ms["morphs"].is_array()) {
						morphs.clear();
						for (const auto& m : ms["morphs"]) {
							if (m.is_string()) {
								// legacy plain-name entries default to a 1.0 multiplier
								morphs.push_back({ m.get<std::string>(), 1.0f });
							} else if (m.is_object() && m.value("name", std::string{}).size()) {
								morphs.push_back({ m.value("name", std::string{}), m.value("size", 1.0f) });
							}
						}
					}
				}

				if (j.contains("boneSizes") && j["boneSizes"].is_object()) {
					const auto& bs = j["boneSizes"];
					if (bs.contains("enabled") && bs["enabled"].is_boolean()) {
						bonesEnabled = bs["enabled"].get<bool>();
					}
					if (bs.contains("bones") && bs["bones"].is_array()) {
						std::vector<BoneEntry> loadedBones;
						for (const auto& b : bs["bones"]) {
							if (!b.is_object() || !b.contains("name") || !b["name"].is_string() ||
							    b["name"].get<std::string>().empty()) {
								continue;
							}
							float scale = 1.0f;
							if (b.contains("scale")) {
								if (!b["scale"].is_number()) {
									continue;
								}
								scale = b["scale"].get<float>();
							}
							loadedBones.push_back({ b["name"].get<std::string>(), scale });
						}
						bones = std::move(loadedBones);
					}
				}
			} catch (const std::exception& e) {
				logger::warn("Failed to parse {}: {}. Defaults restored.", path.generic_string(), e.what());
			}
		}
	}

	void Load()
	{
		std::lock_guard guard(lock);

		defaultMorphs = {
			{ "Breasts", 1.0f }, { "BreastsNewSH", 0.5f }, { "BreastFantasy", 0.5f },
			{ "DoubleMelon", 0.5f },
		};
		morphs = defaultMorphs;
		bonesEnabled = true;
		defaultBones.clear();
		bones.clear();

		LoadMorphs();
		SaveUnlocked();
		generation.fetch_add(1, std::memory_order_relaxed);
	}

	void MarkDirty()
	{
		dirty.store(true);
		lastEdit = std::chrono::steady_clock::now();
		generation.fetch_add(1, std::memory_order_relaxed);
	}

	void FlushIfDue()
	{
		if (!dirty.load() || std::chrono::steady_clock::now() - lastEdit < std::chrono::milliseconds(500)) {
			return;
		}
		dirty.store(false);
		std::lock_guard guard(lock);
		SaveUnlocked();
	}

	Snapshot GetSnapshot()
	{
		std::lock_guard guard(lock);
		Snapshot        snap;
		snap.enabled = enabled;
		snap.dynamicMorphing = dynamicMorphing;
		snap.power = PowerToActorValue(power);
		snap.updateInterval = updateInterval;
		snap.maintInterval = maintInterval;
		snap.updateThreshold = updateThreshold;
		snap.linkPool = linkPool;
		snap.poolMax = static_cast<float>(poolMax);
		snap.morphsEnabled = morphsEnabled;
		snap.morphMultiplier = morphMultiplier;
		snap.morphs = morphs;
		snap.bonesEnabled = bonesEnabled;
		snap.bones = bones;
		return snap;
	}

	std::uint64_t Generation()
	{
		return generation.load(std::memory_order_relaxed);
	}
}
