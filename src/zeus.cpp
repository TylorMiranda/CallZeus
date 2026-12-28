#include "pch.h"
#include "zeus.h"

namespace zeus
{
	namespace
	{
		constexpr RE::FormID kKwDragon = 0x035D59;
		constexpr RE::FormID kKwGiant = 0x10E984;
		constexpr RE::FormID kRaceGiant = 0x0131F9;
		constexpr RE::FormID kLocRefBoss = 0x0130F7;

		constexpr std::uint32_t kRecLights = 'ZMLT';
		constexpr std::uint32_t kRecGhosts = 'ZMGH';

		std::vector<RE::ObjectRefHandle> g_lights;
		std::vector<RE::ActorHandle>     g_ghosts;
		std::vector<RE::FormID>          g_oldLights;
		std::vector<RE::FormID>          g_oldGhosts;

		bool Killable(RE::Actor* a)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			if (a->GetLevel() > player->GetLevel()) {
				return false;
			}
			if (auto base = a->GetActorBase(); base && base->IsUnique()) {
				return false;
			}
			for (RE::FormID kw : { kKwDragon, kKwGiant }) {
				if (auto k = RE::TESForm::LookupByID<RE::BGSKeyword>(kw); k && a->HasKeyword(k)) {
					return false;
				}
			}
			if (auto race = a->GetRace(); race && race->GetFormID() == kRaceGiant) {
				return false;
			}
			if (auto lrt = a->extraList.GetByType<RE::ExtraLocationRefType>(); lrt && lrt->locRefType && lrt->locRefType->GetFormID() == kLocRefBoss) {
				return false;
			}
			return true;
		}

		void ReadIni(const std::string& a_path, Ini& a_out)
		{
			std::ifstream f(a_path);
			std::string   line;
			while (std::getline(f, line)) {
				auto eq = line.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				auto key = line.substr(0, eq);
				std::erase_if(key, [](char c) { return std::isspace(static_cast<unsigned char>(c)); });
				try {
					a_out[key] = std::stof(line.substr(eq + 1));
				} catch (...) {
				}
			}
		}
	}

	RE::TESDataHandler* DH() { return RE::TESDataHandler::GetSingleton(); }

	bool Loaded(std::string_view a_name)
	{
		auto dh = DH();
		return dh && (dh->LookupLoadedModByName(a_name) || dh->LookupLoadedLightModByName(a_name));
	}

	RE::Actor* FindZeus()
	{
		auto dh = DH();
		if (!dh || !Loaded(kWarband) || !Loaded(kWarbandZeus)) {
			return nullptr;
		}
		auto ref = dh->LookupForm<RE::TESObjectREFR>(kWarbandDogRef, kWarband);
		return ref ? ref->As<RE::Actor>() : nullptr;
	}

	bool Usable(RE::Actor* a)
	{
		return a && !a->IsDead() && !a->IsDisabled() && a->Is3DLoaded();
	}

	bool IsDown(RE::Actor* a)
	{
		return a->AsActorState()->IsBleedingOut();
	}

	bool InParty(RE::Actor* a, RE::Actor* a_zeus)
	{
		return a == RE::PlayerCharacter::GetSingleton() || a == a_zeus || a->IsPlayerTeammate();
	}

	bool OnOurSide(RE::Actor* a, RE::Actor* a_zeus)
	{
		if (InParty(a, a_zeus)) {
			return true;
		}
		auto cmd = a->GetCommandingActor();
		return cmd && InParty(cmd.get(), a_zeus);
	}

	std::vector<RE::Actor*> Nearby()
	{
		std::vector<RE::Actor*> out;
		auto                    player = RE::PlayerCharacter::GetSingleton();
		if (Usable(player)) {
			out.push_back(player);
		}
		if (auto procs = RE::ProcessLists::GetSingleton()) {
			for (auto& h : procs->highActorHandles) {
				auto ap = h.get();
				if (ap && ap.get() != player && Usable(ap.get())) {
					out.push_back(ap.get());
				}
			}
		}
		return out;
	}

	// Enemies: actors in combat who are fighting our side or are hostile to the player.
	std::vector<RE::Actor*> Enemies(RE::Actor* a_zeus, bool* a_ourSideFighting)
	{
		std::vector<RE::Actor*> out;
		auto                    player = RE::PlayerCharacter::GetSingleton();
		bool                    fighting = player->IsInCombat();
		for (auto a : Nearby()) {
			if (OnOurSide(a, a_zeus)) {
				fighting = fighting || a->IsInCombat();
				continue;
			}
			if (!a->IsInCombat()) {
				continue;
			}
			auto tgt = a->GetActorRuntimeData().currentCombatTarget.get();
			if ((tgt && OnOurSide(tgt.get(), a_zeus)) || a->IsHostileToActor(player)) {
				out.push_back(a);
			}
		}
		if (a_ourSideFighting) {
			*a_ourSideFighting = fighting || !out.empty();
		}
		return out;
	}

	float Dist2D(const RE::NiPoint3& a, const RE::NiPoint3& b)
	{
		return std::hypot(a.x - b.x, a.y - b.y);
	}

	float MaxValue(RE::Actor* a, RE::ActorValue a_av)
	{
		return a->AsActorValueOwner()->GetPermanentActorValue(a_av) + a->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, a_av);
	}

	void Play(RE::BGSSoundDescriptorForm* a_snd, const RE::NiPoint3& a_pos, float a_vol, RE::BSSoundHandle* a_out)
	{
		auto am = RE::BSAudioManager::GetSingleton();
		if (!a_snd || !am || a_vol <= 0.0f) {
			return;
		}
		RE::BSSoundHandle h;
		if (am->GetSoundHandle(h, a_snd)) {
			h.SetPosition(a_pos);
			h.SetVolume(a_vol);
			h.Play();
			if (a_out) {
				*a_out = h;
			}
		}
	}

	void Play(RE::FormID a_id, const RE::NiPoint3& a_pos, float a_vol)
	{
		Play(RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(a_id), a_pos, a_vol);
	}

	void Smite(RE::Actor* a, RE::Actor* a_caster, RE::FormID a_spell)
	{
		auto  av = a->AsActorValueOwner();
		float mag = Killable(a) ? av->GetActorValue(RE::ActorValue::kHealth) + 1000.0f : 0.4f * MaxValue(a, RE::ActorValue::kHealth);
		auto  spell = Form<RE::SpellItem>(a_spell);
		if (spell && a_caster) {
			if (auto mc = a_caster->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
				mc->CastSpellImmediate(spell, false, a, 1.0f, false, mag, a_caster);
				return;
			}
		}
		av->DamageActorValue(RE::ActorValue::kHealth, mag);
	}

	RE::ObjectRefHandle PlaceLight(RE::FormID a_light, const RE::NiPoint3& a_pos)
	{
		auto light = Form<RE::TESObjectLIGH>(a_light);
		auto player = RE::PlayerCharacter::GetSingleton();
		if (light && player) {
			if (auto ref = player->PlaceObjectAtMe(light, false)) {
				ref->SetPosition(a_pos);
				auto h = ref->GetHandle();
				g_lights.push_back(h);
				return h;
			}
		}
		return {};
	}

	void SetLight(const RE::ObjectRefHandle& a_ref, float a_fade)
	{
		if (auto ref = a_ref.get()) {
			if (auto xl = ref->extraList.GetByType<RE::ExtraLight>(); xl && xl->lightData && xl->lightData->light) {
				xl->lightData->light->GetLightRuntimeData().fade = a_fade;
			}
		}
	}

	void RemoveLight(RE::ObjectRefHandle& a_ref)
	{
		if (auto ref = a_ref.get()) {
			ref->Disable();
			ref->SetDelete(true);
			std::erase_if(g_lights, [&](const RE::ObjectRefHandle& h) { return h == a_ref; });
		}
		a_ref = {};
	}

	bool IsGhost(RE::Actor* a)
	{
		if (auto x = a->extraList.GetByType<RE::ExtraGhost>(); x && x->ghost) {
			return true;
		}
		auto base = a->GetActorBase();
		return base && base->IsGhost();
	}

	void SetGhost(RE::Actor* a, bool a_on)
	{
		auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		if (!policy) {
			return;
		}
		auto handle = policy->GetHandleForObject(static_cast<RE::VMTypeID>(RE::FormType::ActorCharacter), a);
		if (handle == policy->EmptyHandle()) {
			return;
		}
		auto args = RE::MakeFunctionArguments(static_cast<bool>(a_on));
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
		vm->DispatchMethodCall(handle, "Actor", "SetGhost", args, none);
		std::erase_if(g_ghosts, [&](const RE::ActorHandle& h) { return h.get().get() == a; });
		if (a_on) {
			g_ghosts.push_back(a->GetHandle());
		}
	}

	void ReleaseGhosts()
	{
		auto list = g_ghosts;
		for (auto& h : list) {
			if (auto a = h.get()) {
				SetGhost(a.get(), false);
			}
		}
		g_ghosts.clear();
	}

	Ini ReadSettings()
	{
		Ini         out;
		std::string mod(kMagic.substr(0, kMagic.size() - 4));
		ReadIni("Data/MCM/Config/" + mod + "/settings.ini", out);
		ReadIni("Data/MCM/Settings/" + mod + ".ini", out);
		return out;
	}

	float Get(const Ini& a_ini, const char* a_key, float a_default)
	{
		auto it = a_ini.find(a_key);
		return it == a_ini.end() ? a_default : it->second;
	}

	void Save(SKSE::SerializationInterface* a_intfc)
	{
		auto write = [&](std::uint32_t a_type, const std::vector<RE::FormID>& a_ids) {
			if (a_ids.empty() || !a_intfc->OpenRecord(a_type, 1)) {
				return;
			}
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(a_ids.size()));
			for (auto id : a_ids) {
				a_intfc->WriteRecordData(id);
			}
		};
		std::vector<RE::FormID> ids;
		for (auto& h : g_lights) {
			if (auto r = h.get()) {
				ids.push_back(r->GetFormID());
			}
		}
		write(kRecLights, ids);
		ids.clear();
		for (auto& h : g_ghosts) {
			if (auto r = h.get()) {
				ids.push_back(r->GetFormID());
			}
		}
		write(kRecGhosts, ids);
	}

	void Load(SKSE::SerializationInterface* a_intfc)
	{
		std::uint32_t type = 0, version = 0, length = 0;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type != kRecLights && type != kRecGhosts) {
				continue;
			}
			std::uint32_t n = 0;
			a_intfc->ReadRecordData(n);
			for (std::uint32_t i = 0; i < n && i < 256; ++i) {
				RE::FormID old = 0, now = 0;
				a_intfc->ReadRecordData(old);
				if (a_intfc->ResolveFormID(old, now)) {
					(type == kRecLights ? g_oldLights : g_oldGhosts).push_back(now);
				}
			}
		}
	}

	void Revert(SKSE::SerializationInterface*)
	{
		g_lights.clear();
		g_ghosts.clear();
		g_oldLights.clear();
		g_oldGhosts.clear();
	}

	void CleanAfterLoad()
	{
		for (auto id : g_oldLights) {
			auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
			if (ref && ref->GetBaseObject() && ref->GetBaseObject()->Is(RE::FormType::Light)) {
				ref->Disable();
				ref->SetDelete(true);
			}
		}
		for (auto id : g_oldGhosts) {
			if (auto a = RE::TESForm::LookupByID<RE::Actor>(id)) {
				SetGhost(a, false);
			}
		}
		if (!g_oldLights.empty() || !g_oldGhosts.empty()) {
			logs::info("save was made during a spell: removed {} lights, ended protection on {} actors", g_oldLights.size(), g_oldGhosts.size());
		}
		g_oldLights.clear();
		g_oldGhosts.clear();
	}
}
