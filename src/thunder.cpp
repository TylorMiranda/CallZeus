#include "pch.h"
#include "thunder.h"
#include "zeus.h"

// When 5+ enemies are bunched inside a 6 m circle while the player or a follower is fighting,
// Zeus barks and calls the Thunder Rune on that spot (no distance limit to Zeus). Cooldown 45 s.
// The visual is one effect NIF (Magic\Zeus\ZeusThunderRune.nif) spawned as a temp effect;
// sound, strike light, screen flash, camera shake and damage are timed here against the same timeline.

namespace thunder
{
	using namespace zeus;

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

		constexpr RE::FormID       kSpell = 0x000811;
		constexpr RE::FormID       kLight = 0x000812;

		// Skyrim.esm forms
		constexpr RE::FormID kSndCharge = 0x03F20C;     // MAGShockChargeSD
		constexpr RE::FormID kSndCrackle = 0x057C6C;    // MAGShockConcentrationBoltSD
		constexpr RE::FormID kSndStrike = 0x044F5C;     // VOCShoutImpactStormCallNearSD
		constexpr RE::FormID kSndThunder = 0x10F1F1;    // AMBWeatherThunderExtra
		constexpr RE::FormID kSndImpact = 0x03F20D;     // MAGShockImpactSD
		constexpr RE::FormID kImod = 0x0D13E9;          // MAGShockExpMassImod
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

		Settings LoadSettings()
		{
			auto     ini = ReadSettings();
			Settings s;
			s.enabled = Get(ini, "bThunderRune", 1.0f) != 0.0f;
			s.volume = std::clamp(Get(ini, "fThunderVolume", 100.0f) / 100.0f, 0.0f, 1.0f);
			return s;
		}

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

		bool Inside(RE::Actor* a)
		{
			auto p = a->GetPosition();
			return Dist2D(p, g_cast.center) <= kRadius && std::abs(p.z - g_cast.center.z) <= kMaxDZ;
		}

		void Hit(RE::Actor* a, RE::Actor* a_caster)
		{
			g_cast.hit.push_back(a->GetHandle());
			Smite(a, a_caster, kSpell);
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
			if (g_cast.t > kStrike + 1.6f) {
				RemoveLight(g_cast.light);
			} else {
				SetLight(g_cast.light, 7.0f * LightEnv(g_cast.t));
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
			g_cast.light = PlaceLight(kLight, a_center + RE::NiPoint3{ 0.0f, 0.0f, 200.0f });
			logs::info("Thunder Rune cast at ({:.0f}, {:.0f}, {:.0f})", a_center.x, a_center.y, a_center.z);
		}

		void DoTick(float a_dt)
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
			if (!Usable(zeus) || !zeus->IsPlayerTeammate() || zeus->IsInRagdollState() || IsDown(zeus)) {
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

	}

	void Tick(float a_dt) { DoTick(a_dt); }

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
