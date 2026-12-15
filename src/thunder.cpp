#include "pch.h"
#include "thunder.h"

#include <fstream>

// When 5+ enemies are bunched inside a 6 m circle while the player or a follower is fighting,
// Zeus barks and calls the Thunder Rune on that spot (no distance limit to Zeus). Cooldown 45 s.
// The visual is one effect NIF (Magic\Zeus\ZeusThunderRune.nif) spawned as a temp effect;
// sound, strike light, screen flash, camera shake and damage are timed here against the same timeline.

namespace thunder
{
	namespace
	{
		constexpr float kRadius = 420.0f;     // 6 m
		constexpr float kMaxDZ = 300.0f;
		constexpr int   kMinEnemies = 5;
		constexpr float kCooldown = 45.0f;
		constexpr float kStrike = 1.90f;      // matches the NIF timeline
		constexpr float kLife = 6.5f;
		constexpr float kScanEvery = 0.25f;
		constexpr float kActiveUntil = 4.8f;  // rune fades out; until then enemies inside are hit and held
		constexpr float kWall = 25.0f;        // trapped enemies are held this far inside the edge
		constexpr const char* kModel = "Magic\\Zeus\\ZeusThunderRune.nif";
		constexpr const char* kBoltModel = "Magic\\Zeus\\ZeusThunderBolt.nif";

		constexpr std::string_view kWarband = "Warband.esp";
		constexpr std::string_view kWarbandZeus = "Warband - Zeus.esp";
		constexpr std::string_view kZeusTest = "Zeus Test.esp";
		constexpr RE::FormID       kWarbandDogRef = 0x00093F;
		constexpr RE::FormID       kTestDogNPC = 0x000803;
		constexpr RE::FormID       kSpell = 0x000811;
		constexpr RE::FormID       kLight = 0x000812;

		// Skyrim.esm forms
		constexpr RE::FormID kSndCharge = 0x03F20C;     // MAGShockChargeSD
		constexpr RE::FormID kSndCrackle = 0x057C6C;    // MAGShockConcentrationBoltSD
		constexpr RE::FormID kSndStrike = 0x044F5C;     // VOCShoutImpactStormCallNearSD
		constexpr RE::FormID kSndThunder = 0x10F1F1;    // AMBWeatherThunderExtra
		constexpr RE::FormID kSndImpact = 0x03F20D;     // MAGShockImpactSD
		constexpr RE::FormID kImod = 0x0D13E9;          // MAGShockExpMassImod
		constexpr RE::FormID kKwDragon = 0x035D59;
		constexpr RE::FormID kKwGiant = 0x10E984;
		constexpr RE::FormID kRaceGiant = 0x0131F9;
		constexpr RE::FormID kLocRefBoss = 0x0130F7;

		struct Cue { float t; RE::FormID snd; };
		constexpr std::array<Cue, 8> kCues{ { { 0.00f, kSndCharge }, { 0.90f, kSndCrackle }, { 1.45f, kSndCrackle }, { kStrike, kSndStrike }, { kStrike, kSndStrike },
			{ kStrike + 0.03f, kSndThunder }, { kStrike + 0.10f, kSndImpact }, { kStrike + 0.24f, kSndImpact } } };
		// bolt stroke times in the NIF (for the strike light)
		constexpr std::array<float, 12> kBolts{ 1.90f, 1.93f, 1.95f, 1.98f, 2.02f, 2.06f, 2.13f, 2.18f, 2.24f, 2.30f, 2.36f, 2.50f };

		struct Settings
		{
			bool  enabled = true;
			float volume = 1.0f;
		};

		struct Cast
		{
			bool                active = false;
			float               t = 0.0f;
			std::size_t         cue = 0;
			bool                struck = false;
			RE::NiPoint3        center{};
			RE::ActorHandle     caster{};
			RE::ObjectRefHandle light{};
			Settings            settings{};
			std::vector<RE::ActorHandle> trapped;
			std::vector<RE::ActorHandle> hit;
		};

		bool Has(const std::vector<RE::ActorHandle>& a_list, RE::Actor* a)
		{
			for (auto& h : a_list) {
				if (h.get().get() == a) {
					return true;
				}
			}
			return false;
		}

		Cast     g_cast;
		float    g_cooldown = 0.0f;
		float    g_scan = 0.0f;
		Settings g_settings;
		float    g_settingsAge = 1e9f;

		REL::Relocation<void(RE::PlayerCharacter*, float)> g_update;

		RE::TESDataHandler* DH() { return RE::TESDataHandler::GetSingleton(); }

		bool Loaded(std::string_view a_name)
		{
			auto dh = DH();
			return dh && (dh->LookupLoadedModByName(a_name) || dh->LookupLoadedLightModByName(a_name));
		}

		std::string_view ZeusPlugin()
		{
			if (Loaded(kWarband) && Loaded(kWarbandZeus)) {
				return kWarbandZeus;
			}
			if (Loaded(kZeusTest)) {
				return kZeusTest;
			}
			return {};
		}

		void ReadIni(const std::string& a_path, Settings& a_out)
		{
			std::ifstream f(a_path);
			std::string   line;
			while (std::getline(f, line)) {
				auto eq = line.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				auto key = line.substr(0, eq);
				auto val = line.substr(eq + 1);
				std::erase_if(key, [](char c) { return std::isspace(static_cast<unsigned char>(c)); });
				try {
					if (key == "bThunderRune") {
						a_out.enabled = std::stof(val) != 0.0f;
					} else if (key == "fThunderVolume") {
						a_out.volume = std::clamp(std::stof(val) / 100.0f, 0.0f, 1.0f);
					}
				} catch (...) {
				}
			}
		}

		Settings LoadSettings()
		{
			Settings s;
			auto     plugin = ZeusPlugin();
			if (plugin.empty()) {
				return s;
			}
			std::string mod(plugin.substr(0, plugin.size() - 4));
			ReadIni("Data/MCM/Config/" + mod + "/settings.ini", s);
			ReadIni("Data/MCM/Settings/" + mod + ".ini", s);
			return s;
		}

		RE::Actor* FindByBase(RE::TESNPC* a_base)
		{
			auto procs = RE::ProcessLists::GetSingleton();
			if (!procs) {
				return nullptr;
			}
			for (auto& h : procs->highActorHandles) {
				auto a = h.get();
				if (a && a->GetActorBase() == a_base && !a->IsDead()) {
					return a.get();
				}
			}
			return nullptr;
		}

		RE::Actor* FindZeus()
		{
			auto dh = DH();
			auto plugin = ZeusPlugin();
			if (!dh || plugin.empty()) {
				return nullptr;
			}
			if (plugin == kWarbandZeus) {
				auto ref = dh->LookupForm<RE::TESObjectREFR>(kWarbandDogRef, kWarband);
				return ref ? ref->As<RE::Actor>() : nullptr;
			}
			auto npc = dh->LookupForm<RE::TESNPC>(kTestDogNPC, kZeusTest);
			return npc ? FindByBase(npc) : nullptr;
		}

		bool Usable(RE::Actor* a)
		{
			return a && !a->IsDead() && !a->IsDisabled() && a->Is3DLoaded();
		}

		bool OnOurSide(RE::Actor* a, RE::Actor* a_zeus)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			if (a == player || a == a_zeus || a->IsPlayerTeammate()) {
				return true;
			}
			if (auto cmd = a->GetCommandingActor(); cmd && (cmd.get() == player || cmd->IsPlayerTeammate())) {
				return true;
			}
			return false;
		}

		// Enemies: actors fighting the player, a follower or Zeus (hostile and in combat).
		std::vector<RE::Actor*> Enemies(RE::Actor* a_zeus, bool* a_ourSideFighting)
		{
			std::vector<RE::Actor*> out;
			auto                    player = RE::PlayerCharacter::GetSingleton();
			auto                    procs = RE::ProcessLists::GetSingleton();
			bool                    fighting = player->IsInCombat();
			if (!procs) {
				return out;
			}
			for (auto& h : procs->highActorHandles) {
				auto ap = h.get();
				auto a = ap.get();
				if (!Usable(a)) {
					continue;
				}
				if (OnOurSide(a, a_zeus)) {
					fighting = fighting || a->IsInCombat();
					continue;
				}
				if (!a->IsInCombat()) {
					continue;
				}
				auto tgt = a->GetActorRuntimeData().currentCombatTarget.get();
				bool targetsUs = tgt && OnOurSide(tgt.get(), a_zeus);
				if (targetsUs || a->IsHostileToActor(player)) {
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

		int CountIn(const std::vector<RE::Actor*>& a_en, const RE::NiPoint3& c, std::vector<RE::Actor*>* a_members = nullptr)
		{
			int n = 0;
			for (auto a : a_en) {
				auto p = a->GetPosition();
				if (Dist2D(p, c) <= kRadius && std::abs(p.z - c.z) <= kMaxDZ) {
					++n;
					if (a_members) {
						a_members->push_back(a);
					}
				}
			}
			return n;
		}

		bool BestCluster(const std::vector<RE::Actor*>& a_en, RE::NiPoint3& a_center)
		{
			if (static_cast<int>(a_en.size()) < kMinEnemies) {
				return false;
			}
			std::vector<RE::NiPoint3> cand;
			for (std::size_t i = 0; i < a_en.size(); ++i) {
				auto pi = a_en[i]->GetPosition();
				cand.push_back(pi);
				for (std::size_t j = i + 1; j < a_en.size(); ++j) {
					auto pj = a_en[j]->GetPosition();
					if (Dist2D(pi, pj) < 2.0f * kRadius) {
						cand.push_back((pi + pj) * 0.5f);
					}
				}
			}
			int          best = 0;
			RE::NiPoint3 bestC{};
			for (auto& c : cand) {
				std::vector<RE::Actor*> m;
				int                     n = CountIn(a_en, c, &m);
				if (n < kMinEnemies) {
					continue;
				}
				RE::NiPoint3       cen{};
				std::vector<float> zs;
				for (auto a : m) {
					cen += a->GetPosition();
					zs.push_back(a->GetPositionZ());
				}
				cen /= static_cast<float>(m.size());
				std::nth_element(zs.begin(), zs.begin() + zs.size() / 2, zs.end());
				cen.z = zs[zs.size() / 2];
				int n2 = CountIn(a_en, cen);
				if (n2 >= n && n2 > best) {
					best = n2, bestC = cen;
				} else if (n > best) {
					best = n, bestC = c;
				}
			}
			if (best >= kMinEnemies) {
				a_center = bestC;
				return true;
			}
			return false;
		}

		void Play(RE::FormID a_id, const RE::NiPoint3& a_pos, float a_vol)
		{
			auto sd = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(a_id);
			auto am = RE::BSAudioManager::GetSingleton();
			if (!sd || !am || a_vol <= 0.0f) {
				return;
			}
			RE::BSSoundHandle h;
			if (am->GetSoundHandle(h, sd)) {
				h.SetPosition(a_pos);
				h.SetVolume(a_vol);
				h.Play();
			}
		}

		bool Killable(RE::Actor* a)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			if (a->GetLevel() > player->GetLevel()) {
				return false;
			}
			if (auto base = a->GetActorBase(); base && base->IsUnique()) {
				return false;
			}
			auto dh = DH();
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
			(void)dh;
			return true;
		}

		bool Inside(RE::Actor* a)
		{
			auto p = a->GetPosition();
			return Dist2D(p, g_cast.center) <= kRadius && std::abs(p.z - g_cast.center.z) <= kMaxDZ;
		}

		void Hit(RE::Actor* a, RE::Actor* a_caster)
		{
			g_cast.hit.push_back(a->GetHandle());
			auto  av = a->AsActorValueOwner();
			float mag = Killable(a) ?
			                av->GetActorValue(RE::ActorValue::kHealth) + 1000.0f :
			                0.4f * (av->GetPermanentActorValue(RE::ActorValue::kHealth) + a->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kHealth));
			auto plugin = ZeusPlugin();
			auto spell = plugin.empty() ? nullptr : DH()->LookupForm<RE::SpellItem>(kSpell, plugin);
			if (spell && a_caster) {
				if (auto mc = a_caster->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
					mc->CastSpellImmediate(spell, false, a, 1.0f, false, mag, a_caster);
					return;
				}
			}
			av->DamageActorValue(RE::ActorValue::kHealth, mag);
		}

		void Strike(RE::Actor* a_caster)
		{
			bool dummy = false;
			int  n = 0;
			for (auto a : Enemies(FindZeus(), &dummy)) {
				if (Inside(a) && !Has(g_cast.hit, a)) {
					Hit(a, a_caster);
					++n;
				}
			}
			auto player = RE::PlayerCharacter::GetSingleton();
			float d = player->GetPosition().GetDistance(g_cast.center);
			float closeK = std::clamp(1.25f - d / 5000.0f, 0.25f, 1.0f);
			if (auto imod = RE::TESForm::LookupByID<RE::TESImageSpaceModifier>(kImod)) {
				RE::ImageSpaceModifierInstanceForm::Trigger(imod, closeK, nullptr);
			}
			RE::ShakeCamera(0.9f * closeK, g_cast.center, 0.8f);
			logs::info("Thunder Rune strike: {} enemies hit", n);
		}

		// While the rune is active: enemies inside (or stepping in) are held inside the circle;
		// after the strike, any enemy that steps in is hit by its own bolt.
		void HoldAndCatch(RE::Actor* a_caster)
		{
			bool dummy = false;
			for (auto a : Enemies(FindZeus(), &dummy)) {
				if (!Inside(a)) {
					continue;
				}
				if (!Has(g_cast.trapped, a)) {
					g_cast.trapped.push_back(a->GetHandle());
				}
				if (g_cast.struck && !Has(g_cast.hit, a)) {
					auto p = a->GetPosition();
					if (auto cell = a->GetParentCell()) {
						RE::BSTempEffectParticle::Spawn(cell, 1.0f, kBoltModel, RE::NiPoint3{}, p, 1.0f, 7, nullptr);
					}
					Play(kSndStrike, p, g_cast.settings.volume);
					Hit(a, a_caster);
				}
			}
			for (auto& h : g_cast.trapped) {
				auto ap = h.get();
				auto a = ap.get();
				if (!a || a->IsDead() || !a->Is3DLoaded() || a->IsDisabled()) {
					continue;
				}
				auto  p = a->GetPosition();
				float r = Dist2D(p, g_cast.center);
				float lim = kRadius - kWall;
				if (r > lim && r > 1.0f) {
					float k = lim / r;
					a->SetPosition(RE::NiPoint3{ g_cast.center.x + (p.x - g_cast.center.x) * k, g_cast.center.y + (p.y - g_cast.center.y) * k, p.z }, true);
				}
			}
		}

		// strike light brightness over the timeline (0..1+)
		float LightEnv(float t)
		{
			float e = 0.0f;
			if (t > 0.3f && t < kStrike) {
				e = 0.12f + 0.18f * (t - 0.3f) / (kStrike - 0.3f) + 0.05f * std::sin(t * 47.0f);
			}
			for (std::size_t i = 0; i < kBolts.size(); ++i) {
				float s = kBolts[i];
				float k = i == 0 ? 1.0f : 0.55f;
				float dt = t - s;
				if (dt >= 0.0f && dt < 0.6f) {
					float flick = (dt < 0.05f ? 1.0f : dt < 0.085f ? 0.35f : dt < 0.125f ? 0.8f : dt < 0.17f ? 0.3f : dt < 0.205f ? 0.6f : 0.25f * std::exp(-(dt - 0.205f) * 6.0f));
					e = (std::max)(e, k * flick);
				}
			}
			if (t > kStrike) {
				e = (std::max)(e, 0.22f * std::exp(-(t - kStrike) * 1.6f));
			}
			return e;
		}

		void UpdateLight()
		{
			auto ref = g_cast.light.get();
			if (!ref) {
				return;
			}
			if (g_cast.t > kStrike + 1.6f) {
				ref->Disable();
				ref->SetDelete(true);
				g_cast.light = {};
				return;
			}
			if (auto xl = ref->extraList.GetByType<RE::ExtraLight>(); xl && xl->lightData && xl->lightData->light) {
				xl->lightData->light->GetLightRuntimeData().fade = 7.0f * LightEnv(g_cast.t);
			}
		}

		void Begin(RE::Actor* a_caster, const RE::NiPoint3& a_center, RE::TESObjectCELL* a_cell, const Settings& a_set)
		{
			g_cast = {};
			g_cast.active = true;
			g_cast.center = a_center;
			g_cast.settings = a_set;
			if (a_caster) {
				g_cast.caster = a_caster->GetHandle();
				if (!a_caster->NotifyAnimationGraph("combatIdle2Start")) {   // DogCombatBark
					a_caster->NotifyAnimationGraph("idleDogBarkStart");
				}
			}
			RE::BSTempEffectParticle::Spawn(a_cell, kLife, kModel, RE::NiPoint3{}, a_center, 1.0f, 7, nullptr);
			auto plugin = ZeusPlugin();
			auto light = plugin.empty() ? nullptr : DH()->LookupForm<RE::TESObjectLIGH>(kLight, plugin);
			auto anchor = a_caster ? static_cast<RE::TESObjectREFR*>(a_caster) : RE::PlayerCharacter::GetSingleton();
			if (light) {
				if (auto ref = anchor->PlaceObjectAtMe(light, false)) {
					ref->SetPosition(a_center + RE::NiPoint3{ 0.0f, 0.0f, 200.0f });
					g_cast.light = ref->GetHandle();
				}
			}
			logs::info("Thunder Rune cast at ({:.0f}, {:.0f}, {:.0f})", a_center.x, a_center.y, a_center.z);
		}

		void Tick(float a_dt)
		{
			if (a_dt <= 0.0f || a_dt > 0.5f) {
				return;
			}
			g_settingsAge += a_dt;
			if (g_cast.active) {
				g_cast.t += a_dt;
				float vol = g_cast.settings.volume;
				while (g_cast.cue < kCues.size() && g_cast.t >= kCues[g_cast.cue].t) {
					Play(kCues[g_cast.cue].snd, g_cast.center, vol);
					++g_cast.cue;
				}
				if (!g_cast.struck && g_cast.t >= kStrike) {
					g_cast.struck = true;
					auto caster = g_cast.caster.get();
					Strike(caster.get());
				}
				if (g_cast.t <= kActiveUntil) {
					auto caster = g_cast.caster.get();
					HoldAndCatch(caster.get());
				} else if (!g_cast.trapped.empty()) {
					g_cast.trapped.clear();
				}
				UpdateLight();
				if (g_cast.t >= kLife) {
					g_cast.active = false;
				}
				return;
			}
			g_cooldown = (std::max)(0.0f, g_cooldown - a_dt);
			g_scan += a_dt;
			if (g_cooldown > 0.0f || g_scan < kScanEvery) {
				return;
			}
			g_scan = 0.0f;
			if (g_settingsAge > 5.0f) {
				g_settings = LoadSettings();
				g_settingsAge = 0.0f;
			}
			if (!g_settings.enabled) {
				return;
			}
			auto zeus = FindZeus();
			if (!Usable(zeus) || zeus->IsInRagdollState()) {
				return;
			}
			bool fighting = false;
			auto en = Enemies(zeus, &fighting);
			if (!fighting) {
				return;
			}
			RE::NiPoint3 c;
			if (!BestCluster(en, c)) {
				return;
			}
			RE::TESObjectCELL* cell = nullptr;
			float              best = 1e30f;
			for (auto a : en) {
				float d = Dist2D(a->GetPosition(), c);
				if (d < best && a->GetParentCell()) {
					best = d, cell = a->GetParentCell();
				}
			}
			if (!cell) {
				cell = zeus->GetParentCell();
			}
			g_cooldown = kCooldown;
			Begin(zeus, c, cell, g_settings);
		}

		void Update(RE::PlayerCharacter* a_this, float a_delta)
		{
			g_update(a_this, a_delta);
			Tick(a_delta);
		}
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[0] };
		g_update = vtbl.write_vfunc(0xAD, Update);
		logs::info("Thunder Rune installed");
	}

	void Reset()
	{
		g_cast = {};
		g_cooldown = 0.0f;
		g_scan = 0.0f;
		g_settingsAge = 1e9f;
	}

	void TestCast()
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->GetParentCell()) {
			return;
		}
		float        yaw = player->GetAngleZ();
		RE::NiPoint3 c = player->GetPosition() + RE::NiPoint3{ std::sin(yaw) * 700.0f, std::cos(yaw) * 700.0f, 0.0f };
		auto         zeus = FindZeus();
		Begin(Usable(zeus) ? zeus : nullptr, c, player->GetParentCell(), LoadSettings());
		g_cooldown = kCooldown;
	}
}
