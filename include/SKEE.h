#pragma once

#include <cctype>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

// Minimal consumer-side declaration of the skee64 (RaceMenu / NiOverride)
// plugin interface. Vtable order must match expired6978's skee64/
// IPluginInterface.h exactly — only the virtual function layout matters since
// we call through a pointer returned by the interface-exchange message.

namespace SKEE
{
	class IPluginInterface
	{
	public:
		virtual ~IPluginInterface() = default;

		virtual std::uint32_t GetVersion();
		virtual void          Revert();
	};

	class IInterfaceMap
	{
	public:
		virtual IPluginInterface* QueryInterface(const char* name);
		virtual bool              AddInterface(const char* name, IPluginInterface* pluginInterface);
		virtual IPluginInterface* RemoveInterface(const char* name);
	};

	struct InterfaceExchangeMessage
	{
		enum : std::uint32_t
		{
			kMessage_ExchangeInterface = 0x9E3779B9
		};

		IInterfaceMap* interfaceMap = nullptr;
	};

	class IBodyMorphInterface : public IPluginInterface
	{
	public:
		// Visitor placeholder types — never instantiated by us, they only
		// reserve the correct vtable slots.
		class MorphKeyVisitor
		{
		public:
			virtual void Visit(const char*, float) = 0;
		};
		class StringVisitor
		{
		public:
			virtual void Visit(const char*) = 0;
		};
		class ActorVisitor
		{
		public:
			virtual void Visit(RE::TESObjectREFR*) = 0;
		};
		class MorphValueVisitor
		{
		public:
			virtual void Visit(RE::TESObjectREFR*, const char*, const char*, float) = 0;
		};
		class MorphVisitor
		{
		public:
			virtual void Visit(RE::TESObjectREFR*, const char*) = 0;
		};
		using MorphShapeCallback = void (*)(RE::TESObjectREFR*, RE::NiAVObject*, void*, void*, void*);

		virtual void  SetMorph(RE::TESObjectREFR* actor, const char* morphName, const char* morphKey, float relative);
		virtual float GetMorph(RE::TESObjectREFR* actor, const char* morphName, const char* morphKey);
		virtual void  ClearMorph(RE::TESObjectREFR* actor, const char* morphName, const char* morphKey);

		virtual float GetBodyMorphs(RE::TESObjectREFR* actor, const char* morphName);
		virtual void  ClearBodyMorphNames(RE::TESObjectREFR* actor, const char* morphName);

		virtual void VisitMorphs(RE::TESObjectREFR* actor, MorphVisitor& visitor);
		virtual void VisitKeys(RE::TESObjectREFR* actor, const char* name, MorphKeyVisitor& visitor);
		virtual void VisitMorphValues(RE::TESObjectREFR* actor, MorphValueVisitor& visitor);

		virtual void ClearMorphs(RE::TESObjectREFR* actor);

		virtual void ApplyVertexDiff(RE::TESObjectREFR* refr, RE::NiAVObject* rootNode, bool erase);
		virtual void ApplyBodyMorphs(RE::TESObjectREFR* refr, bool deferUpdate);
		virtual void UpdateModelWeight(RE::TESObjectREFR* refr, bool immediate);

		virtual void          SetCacheLimit(std::uint64_t limit);
		virtual bool          HasMorphs(RE::TESObjectREFR* actor);
		virtual std::uint32_t EvaluateBodyMorphs(RE::TESObjectREFR* actor);

		virtual bool HasBodyMorph(RE::TESObjectREFR* actor, const char* morphName, const char* morphKey);
		virtual bool HasBodyMorphName(RE::TESObjectREFR* actor, const char* morphName);
		virtual bool HasBodyMorphKey(RE::TESObjectREFR* actor, const char* morphKey);
		virtual void ClearBodyMorphKeys(RE::TESObjectREFR* actor, const char* morphKey);
		virtual void VisitStrings(StringVisitor& visitor);
		virtual void VisitActors(ActorVisitor& visitor);
		virtual std::uint64_t ClearMorphCache();
		virtual void          AddMorphShapeCallback(MorphShapeCallback cb, std::uint64_t order);
	};

	class INiTransformInterface : public IPluginInterface
	{
	public:
		struct Position
		{
			float x, y, z;
		};
		struct Rotation
		{
			float heading, attitude, bank;
		};

		class NodeVisitor
		{
		public:
			virtual bool VisitPosition(const char* node, const char* key, Position& position) = 0;
			virtual bool VisitRotation(const char* node, const char* key, Rotation& rotation) = 0;
			virtual bool VisitScale(const char* node, const char* key, float scale) = 0;
			virtual bool VisitScaleMode(const char* node, const char* key, std::uint32_t scaleMode) = 0;
		};

		virtual bool HasNodeTransformPosition(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual bool HasNodeTransformRotation(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual bool HasNodeTransformScale(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual bool HasNodeTransformScaleMode(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);

		virtual void AddNodeTransformPosition(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name, Position& position);
		virtual void AddNodeTransformRotation(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name, Rotation& rotation);
		virtual void AddNodeTransformScale(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name, float scale);
		virtual void AddNodeTransformScaleMode(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name, std::uint32_t scaleMode);

		virtual Position      GetNodeTransformPosition(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual Rotation      GetNodeTransformRotation(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual float         GetNodeTransformScale(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual std::uint32_t GetNodeTransformScaleMode(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);

		virtual bool RemoveNodeTransformPosition(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual bool RemoveNodeTransformRotation(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual bool RemoveNodeTransformScale(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual bool RemoveNodeTransformScaleMode(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node, const char* name);

		virtual bool RemoveNodeTransform(RE::TESObjectREFR* refr, bool firstPerson, bool isFemale, const char* node, const char* name);
		virtual void RemoveAllReferenceTransforms(RE::TESObjectREFR* refr);

		virtual bool GetOverrideNodeTransform(RE::TESObjectREFR* refr, bool firstPerson, bool isFemale, const char* node, const char* name, std::uint16_t key, RE::NiTransform* result);

		virtual void UpdateNodeAllTransforms(RE::TESObjectREFR* ref);

		virtual void VisitNodes(RE::TESObjectREFR* refr, bool firstPerson, bool isFemale, NodeVisitor& visitor);
		virtual void UpdateNodeTransforms(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, const char* node);
	};

	namespace Legacy
	{
		// RaceMenu 0.4.16 passes this object by value. It is std::string plus
		// the cached lowercase FNV hash used by skee's string table.
		class FixedString
		{
		public:
			FixedString() :
				m_internal()
			{
				m_hash = HashLower(m_internal.c_str(), m_internal.size());
			}
			FixedString(const char* str) :
				m_internal(str ? str : "")
			{
				m_hash = HashLower(m_internal.c_str(), m_internal.size());
			}

			[[nodiscard]] const char* c_str() const { return m_internal.c_str(); }

		private:
			static std::size_t HashLower(const char* str, std::size_t count)
			{
				const std::size_t offsetBasis = 14695981039346656037ULL;
				const std::size_t prime = 1099511628211ULL;

				std::size_t value = offsetBasis;
				for (std::size_t i = 0; i < count; ++i) {
					value ^= static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(str[i])));
					value *= prime;
				}
				return value;
			}

			std::string m_internal;
			std::size_t m_hash = 0;
		};

		static_assert(sizeof(FixedString) == 0x28);

		class OverrideVariant
		{
		public:
			enum : std::uint16_t
			{
				kParam_NodeTransformScale = 30
			};
			enum : std::uint8_t
			{
				kType_None = 0,
				kType_Float = 4
			};

			OverrideVariant() = default;

			void SetFloat(std::uint16_t paramKey, std::int8_t componentIndex, float value)
			{
				key = paramKey;
				type = kType_Float;
				index = componentIndex;
				data.f = value;
				str = nullptr;
			}

			std::uint16_t key = 0;
			std::uint8_t  type = kType_None;
			std::int8_t   index = -1;
			union Data
			{
				std::int32_t  i;
				std::uint32_t u;
				float         f;
				bool          b;
				void*         p;

				Data() :
					p(nullptr)
				{}
			} data;
			std::shared_ptr<void> str;
		};

		static_assert(sizeof(OverrideVariant) == 0x20);
		static_assert(offsetof(OverrideVariant, data) == 0x08);
		static_assert(offsetof(OverrideVariant, str) == 0x10);

		class INiTransformInterface : public SKEE::IPluginInterface
		{
		public:
			// Slots 3 and 4 are the old serialization methods. They are never
			// called through this consumer shim, but must occupy those slots so
			// AddNodeTransform lands at slot 5.
			virtual void Reserved03();
			virtual void Reserved04();

			virtual bool AddNodeTransform(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, FixedString node, FixedString name, OverrideVariant& value);
			virtual bool RemoveNodeTransformComponent(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, FixedString node, FixedString name, std::uint16_t key, std::uint16_t index);

			virtual void Reserved07();
			virtual void Reserved08();
			virtual void Reserved09();
			virtual void Reserved10();
			virtual void Reserved11();
			virtual void Reserved12();
			virtual void Reserved13();
			virtual void Reserved14();
			virtual void Reserved15();

			virtual void UpdateNodeTransforms(RE::TESObjectREFR* ref, bool firstPerson, bool isFemale, FixedString node);
		};
	}

	[[nodiscard]] inline IInterfaceMap* GetInterfaceMap()
	{
		auto* messaging = SKSE::GetMessagingInterface();
		if (!messaging) {
			return nullptr;
		}

		InterfaceExchangeMessage msg;
		for (const char* receiver : { "SKEE", "skee" }) {
			msg.interfaceMap = nullptr;
			if (messaging->Dispatch(InterfaceExchangeMessage::kMessage_ExchangeInterface, &msg, sizeof(msg), receiver) &&
			    msg.interfaceMap) {
				return msg.interfaceMap;
			}
		}

		msg.interfaceMap = nullptr;
		messaging->Dispatch(InterfaceExchangeMessage::kMessage_ExchangeInterface, &msg, sizeof(msg), nullptr);
		return msg.interfaceMap;
	}

	[[nodiscard]] inline IBodyMorphInterface* GetBodyMorphInterface(IInterfaceMap* map)
	{
		return map ? static_cast<IBodyMorphInterface*>(map->QueryInterface("BodyMorph")) : nullptr;
	}

	[[nodiscard]] inline INiTransformInterface* GetNiTransformInterface(IInterfaceMap* map)
	{
		return map ? static_cast<INiTransformInterface*>(map->QueryInterface("NiTransform")) : nullptr;
	}

	[[nodiscard]] inline IBodyMorphInterface* GetBodyMorphInterface()
	{
		return GetBodyMorphInterface(GetInterfaceMap());
	}
}
