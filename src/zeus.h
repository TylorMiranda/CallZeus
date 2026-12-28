#pragma once

#include <map>

// Shared by both of Zeus's spells: who Zeus is, who is on our side, sounds, lights, damage, settings.
namespace zeus
{
	inline constexpr std::string_view kWarband = "Warband.esp";
	inline constexpr std::string_view kWarbandZeus = "Warband - Zeus.esp";
	inline constexpr std::string_view kMagic = "Warband - Zeus Magic.esp";
	inline constexpr RE::FormID       kWarbandDogRef = 0x00093F;

	RE::TESDataHandler* DH();
	bool                Loaded(std::string_view a_name);

	template <class T>
	T* Form(RE::FormID a_id)  // a record of this add-on
	{
		auto dh = DH();
		return dh ? dh->LookupForm<T>(a_id, kMagic) : nullptr;
	}

	RE::Actor* FindZeus();
	bool       Usable(RE::Actor* a);
	bool       IsDown(RE::Actor* a);
	bool       InParty(RE::Actor* a, RE::Actor* a_zeus);    // the player, followers, Zeus
	bool       OnOurSide(RE::Actor* a, RE::Actor* a_zeus);  // the same, plus anything they command
	std::vector<RE::Actor*> Nearby();                       // every usable actor in high process, player included
	std::vector<RE::Actor*> Enemies(RE::Actor* a_zeus, bool* a_ourSideFighting);

	float Dist2D(const RE::NiPoint3& a, const RE::NiPoint3& b);
	float MaxValue(RE::Actor* a, RE::ActorValue a_av);

	void Play(RE::FormID a_id, const RE::NiPoint3& a_pos, float a_vol);
	void Play(RE::BGSSoundDescriptorForm* a_snd, const RE::NiPoint3& a_pos, float a_vol, RE::BSSoundHandle* a_out = nullptr);

	// Kills an enemy at or below the player's level (not bosses, uniques, dragons, giants); others lose 40% of max health.
	void Smite(RE::Actor* a, RE::Actor* a_caster, RE::FormID a_spell);

	RE::ObjectRefHandle PlaceLight(RE::FormID a_light, const RE::NiPoint3& a_pos);
	void                SetLight(const RE::ObjectRefHandle& a_ref, float a_fade);
	void                RemoveLight(RE::ObjectRefHandle& a_ref);

	void SetGhost(RE::Actor* a, bool a_on);  // through the engine's own Actor.SetGhost
	bool IsGhost(RE::Actor* a);
	void ReleaseGhosts();

	using Ini = std::map<std::string, float>;
	Ini   ReadSettings();
	float Get(const Ini& a_ini, const char* a_key, float a_default);

	// Lights and protection that exist while a spell runs are written to the co-save, and undone when such a save loads.
	void Save(SKSE::SerializationInterface* a_intfc);
	void Load(SKSE::SerializationInterface* a_intfc);
	void Revert(SKSE::SerializationInterface* a_intfc);
	void CleanAfterLoad();
}
