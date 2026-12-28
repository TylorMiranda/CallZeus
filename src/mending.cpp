#include "pch.h"
#include "mending.h"
#include "zeus.h"

// When the player, a follower or Zeus himself is knocked down (bleeding out) and Zeus has the magicka, he casts
// a 7 m healing rune: under himself if he is the one down, otherwise under whoever is down.
// For 10 s the player and followers inside it take no damage and regain 10% of max health per second.
// Leaving the circle ends both; stepping back in gives them back. Hostile undead inside are hit once a second.

namespace mending
{
	using namespace zeus;

	namespace
	{
		constexpr float       kRadius = 490.0f;  // 7 m
		constexpr float       kMaxDZ = 300.0f;
		constexpr float       kActive = 10.0f;
		constexpr float       kLife = 12.0f;  // matches the NIF timeline
		constexpr float       kFlash = 0.90f;
		constexpr float       kTwinkleAt = 1.5f;
		constexpr float       kHealPerSec = 0.10f;
		constexpr float       kScanEvery = 0.25f;
		constexpr float       kMinPool = 100.0f;       // Zeus gets at least this much magicka
		constexpr float       kRefillSeconds = 90.0f;  // empty to full, on top of the game's own regeneration
		constexpr const char* kModel = "Magic\\Zeus\\ZeusMendingRune.nif";

		constexpr RE::FormID kSpell = 0x000815;
		constexpr RE::FormID kFlashLight = 0x000816;
		constexpr RE::FormID kSparkleLight = 0x000817;
		constexpr RE::FormID kWhoosh = 0x000818;
		constexpr RE::FormID kTwinkle = 0x000819;
		constexpr RE::FormID kSndCharge = 0x03F20C;  // MAGShockChargeSD: category and output model are copied from it
		constexpr RE::FormID kKwUndead = 0x013796;   // ActorTypeUndead

		struct Settings
		{
			bool  enabled = true;
			float volume = 1.0f;
			float cost = 0.5f;  // share of Zeus's maximum magicka
		};

		struct Guarded
		{
			RE::ActorHandle who{};
			float           health = 0.0f;
			bool            ghosted = false;  // true when the ghost state is ours, not the actor's own
			bool            inside = true;
		};

		struct Cast
		{
			bool                                   active = false;
			bool                                   twinkled = false;
			bool                                   placed = false;
			float                                  t = 0.0f;
			float                                  undead = 0.0f;
			RE::NiPoint3                           center{};
			RE::NiPoint3                           normal{ 0.0f, 0.0f, 1.0f };
			float                                  lift = 0.0f;
			float                                  heading = 0.0f;
			RE::ActorHandle                        caster{};
			Settings                               settings{};
			RE::ObjectRefHandle                    flash{};
			std::array<RE::ObjectRefHandle, 6>     sparkles{};
			std::vector<Guarded>                   guarded;
			RE::NiPointer<RE::BSTempEffectParticle> effect;
			RE::BSSoundHandle                      twinkle{};
		};

		Cast     g_cast;
		Settings g_settings;
		float    g_settingsAge = 1e9f;
		float    g_scan = 0.0f;

		Settings LoadSettings()
		{
			auto     ini = ReadSettings();
			Settings s;
			s.enabled = Get(ini, "bMendingRune", 1.0f) != 0.0f;
			s.volume = std::clamp(Get(ini, "fMendingVolume", 100.0f) / 100.0f, 0.0f, 1.0f);
			s.cost = std::clamp(Get(ini, "fMendingCost", 50.0f) / 100.0f, 0.0f, 1.0f);
			return s;
		}

		bool Inside(RE::Actor* a)
		{
			auto p = a->GetPosition();
			return Dist2D(p, g_cast.center) <= kRadius && std::abs(p.z - g_cast.center.z) <= kMaxDZ;
		}

		// The rune is a flat 14 m disc. Outdoors, tilt it to the slope and lift it over bumps so the ground doesn't hide it.
		void FitGround()
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			auto cell = player->GetParentCell();
			auto tes = RE::TES::GetSingleton();
			if (!cell || cell->IsInteriorCell() || !tes) {
				return;
			}
			std::vector<RE::NiPoint3> pts;
			for (int ring = 1; ring <= 3; ++ring) {
				for (int i = 0; i < 12; ++i) {
					float        an = static_cast<float>(i) * 0.5235988f, r = kRadius * static_cast<float>(ring) / 3.0f;
					RE::NiPoint3 d{ std::cos(an) * r, std::sin(an) * r, 0.0f };
					float        h = 0.0f;
					if (!tes->GetLandHeight(g_cast.center + d, h)) {
						return;
					}
					d.z = h - g_cast.center.z;
					pts.push_back(d);
				}
			}
			// standing on a bridge, a floor or a rock: the terrain is not what's under the rune
			float under = 0.0f;
			if (!tes->GetLandHeight(g_cast.center, under) || std::abs(under - g_cast.center.z) > 60.0f) {
				return;
			}
			float sxx = 0.0f, syy = 0.0f, sxz = 0.0f, syz = 0.0f;  // the sample points are symmetric, so the fit separates
			for (auto& p : pts) {
				sxx += p.x * p.x, syy += p.y * p.y, sxz += p.x * p.z, syz += p.y * p.z;
			}
			float gx = std::clamp(sxz / sxx, -0.7f, 0.7f), gy = std::clamp(syz / syy, -0.7f, 0.7f);
			for (auto& p : pts) {
				g_cast.lift = (std::max)(g_cast.lift, p.z - gx * p.x - gy * p.y);
			}
			g_cast.lift = (std::min)(g_cast.lift, 45.0f);
			RE::NiPoint3 n{ -gx, -gy, 1.0f };
			g_cast.normal = n / n.Length();
		}

		// Turn the art upright for the player. The model loads in the background, so this waits until it is there.
		void PlaceArt()
		{
			if (g_cast.placed || !g_cast.effect || !g_cast.effect->particleObject) {
				return;
			}
			g_cast.placed = true;
			auto&        n = g_cast.normal;
			RE::NiPoint3 up{ std::sin(g_cast.heading), std::cos(g_cast.heading), 0.0f };
			up = up - n * up.Dot(n);
			up = up / up.Length();
			auto  right = up.Cross(n);
			RE::NiMatrix3 rot;
			for (int i = 0; i < 3; ++i) {
				rot.entry[i][0] = i == 0 ? right.x : i == 1 ? right.y : right.z;
				rot.entry[i][1] = i == 0 ? up.x : i == 1 ? up.y : up.z;
				rot.entry[i][2] = i == 0 ? n.x : i == 1 ? n.y : n.z;
			}
			for (auto* tf : { &g_cast.effect->particleObject->local, &g_cast.effect->particleEffectTransform }) {
				tf->rotate = rot;
				tf->translate.z += g_cast.lift;
			}
		}

		void Protect(float a_dt)
		{
			auto zeus = FindZeus();
			for (auto a : Nearby()) {
				bool in = g_cast.t <= kActive && InParty(a, zeus) && Inside(a);
				auto it = std::find_if(g_cast.guarded.begin(), g_cast.guarded.end(), [&](const Guarded& g) { return g.who.get().get() == a; });
				auto av = a->AsActorValueOwner();
				if (!in) {
					if (it != g_cast.guarded.end() && it->inside) {
						it->inside = false;
						if (it->ghosted) {
							SetGhost(a, false);
						}
					}
					continue;
				}
				float hp = av->GetActorValue(RE::ActorValue::kHealth);
				if (it == g_cast.guarded.end()) {
					Guarded g{ a->GetHandle(), hp, !IsGhost(a) };
					if (g.ghosted) {
						SetGhost(a, true);
					}
					g_cast.guarded.push_back(g);
					it = g_cast.guarded.end() - 1;
				} else if (!it->inside) {
					it->inside = true;
					it->health = hp;
					if (it->ghosted) {
						SetGhost(a, true);
					}
				}
				// ghosts can't be hit; poison and fire already on them is given back here
				float max = MaxValue(a, RE::ActorValue::kHealth);
				float want = (std::min)(max, (std::max)(hp, it->health) + max * kHealPerSec * a_dt);
				if (want > hp) {
					av->RestoreActorValue(RE::ActorValue::kHealth, want - hp);
				}
				it->health = av->GetActorValue(RE::ActorValue::kHealth);
			}
		}

		void EndProtection()
		{
			for (auto& g : g_cast.guarded) {
				if (auto a = g.who.get(); a && g.ghosted && g.inside) {
					SetGhost(a.get(), false);
				}
			}
			g_cast.guarded.clear();
		}

		void BurnUndead()
		{
			auto kw = RE::TESForm::LookupByID<RE::BGSKeyword>(kKwUndead);
			auto zeus = FindZeus();
			auto player = RE::PlayerCharacter::GetSingleton();
			auto caster = g_cast.caster.get();
			if (!kw) {
				return;
			}
			int n = 0;
			for (auto a : Nearby()) {
				if (OnOurSide(a, zeus) || !Inside(a) || !a->IsHostileToActor(player)) {
					continue;
				}
				auto race = a->GetRace();
				if (a->HasKeyword(kw) || (race && race->HasKeyword(kw))) {
					Smite(a, caster.get(), kSpell);
					++n;
				}
			}
			if (n) {
				logs::info("Mending Rune: {} undead burned", n);
			}
		}

		void Lights()
		{
			float t = g_cast.t;
			if (g_cast.flash) {
				float e = t < 0.6f ? 0.25f * t : t < kFlash ? 0.15f + 0.85f * (t - 0.6f) / (kFlash - 0.6f) : 0.30f + 0.70f * std::exp(-(t - kFlash) * 1.7f);
				if (t > kActive) {
					e *= std::clamp((11.2f - t) / 1.2f, 0.0f, 1.0f);
				}
				SetLight(g_cast.flash, 2.6f * e);
				if (t > 11.3f) {
					RemoveLight(g_cast.flash);
				}
			}
			for (std::size_t i = 0; i < g_cast.sparkles.size(); ++i) {
				if (!g_cast.sparkles[i]) {
					continue;
				}
				float ph = static_cast<float>(i) * 1.7f;
				float in = std::clamp((t - 1.6f) / 1.6f, 0.0f, 1.0f) * std::clamp((11.3f - t) / 1.0f, 0.0f, 1.0f);
				float tw = 0.55f + 0.30f * std::sin(t * 5.3f + ph) + 0.15f * std::sin(t * 13.0f + ph * 2.3f);
				SetLight(g_cast.sparkles[i], 1.5f * in * tw);
				if (t > 11.4f) {
					RemoveLight(g_cast.sparkles[i]);
				}
			}
		}

		void Finish()
		{
			EndProtection();
			RemoveLight(g_cast.flash);
			for (auto& s : g_cast.sparkles) {
				RemoveLight(s);
			}
			g_cast = {};
		}

		void Begin(RE::Actor* a_caster, const RE::NiPoint3& a_center, RE::TESObjectCELL* a_cell, const Settings& a_set)
		{
			g_cast = {};
			g_cast.active = true;
			g_cast.center = a_center;
			g_cast.settings = a_set;
			g_cast.undead = 0.0f;
			if (a_caster) {
				g_cast.caster = a_caster->GetHandle();
				if (!IsDown(a_caster) && !a_caster->NotifyAnimationGraph("idleDogBarkStart")) {
					a_caster->NotifyAnimationGraph("combatIdle2Start");
				}
			}
			auto player = RE::PlayerCharacter::GetSingleton();
			auto d = a_center - player->GetPosition();
			g_cast.heading = std::hypot(d.x, d.y) > 100.0f ? std::atan2(d.x, d.y) : player->GetAngleZ();
			FitGround();
			g_cast.effect.reset(RE::BSTempEffectParticle::Spawn(a_cell, kLife, kModel, RE::NiPoint3{}, a_center, 1.0f, 7, nullptr));
			g_cast.flash = PlaceLight(kFlashLight, a_center + RE::NiPoint3{ 0.0f, 0.0f, 130.0f });
			for (std::size_t i = 0; i < g_cast.sparkles.size(); ++i) {
				float an = static_cast<float>(i) * 1.0471976f + 0.4f, r = kRadius * (i % 2 ? 0.45f : 0.8f);
				g_cast.sparkles[i] = PlaceLight(kSparkleLight, a_center + RE::NiPoint3{ std::cos(an) * r, std::sin(an) * r, 70.0f + g_cast.lift });
			}
			Play(Form<RE::BGSSoundDescriptorForm>(kWhoosh), a_center + RE::NiPoint3{ 0.0f, 0.0f, 80.0f }, a_set.volume);
			logs::info("Mending Rune cast at ({:.0f}, {:.0f}, {:.0f}), lift {:.0f}, slope normal z {:.2f}", a_center.x, a_center.y, a_center.z, g_cast.lift, g_cast.normal.z);
		}

		void Run(float a_dt)
		{
			g_cast.t += a_dt;
			PlaceArt();
			Protect(a_dt);
			if (g_cast.t <= kActive) {
				g_cast.undead -= a_dt;
				if (g_cast.undead <= 0.0f) {
					g_cast.undead += 1.0f;
					BurnUndead();
				}
			}
			if (!g_cast.twinkled && g_cast.t >= kTwinkleAt) {
				g_cast.twinkled = true;
				Play(Form<RE::BGSSoundDescriptorForm>(kTwinkle), g_cast.center + RE::NiPoint3{ 0.0f, 0.0f, 80.0f }, g_cast.settings.volume, &g_cast.twinkle);
			}
			Lights();
			if (g_cast.t >= kLife) {
				Finish();
			}
		}

		// Zeus is a dog, so he may have no magicka of his own: give him a pool, and refill it slowly.
		void Magicka(RE::Actor* a_zeus, float a_dt)
		{
			auto  av = a_zeus->AsActorValueOwner();
			float max = MaxValue(a_zeus, RE::ActorValue::kMagicka);
			if (max < kMinPool) {
				av->ModBaseActorValue(RE::ActorValue::kMagicka, kMinPool - max);
				logs::info("Zeus's magicka raised from {:.0f} to {:.0f}", max, MaxValue(a_zeus, RE::ActorValue::kMagicka));
				return;
			}
			float now = av->GetActorValue(RE::ActorValue::kMagicka);
			if (now < max) {
				av->RestoreActorValue(RE::ActorValue::kMagicka, (std::min)(max - now, max / kRefillSeconds * a_dt));
			}
		}

		bool NeedsHelp(RE::Actor* a)
		{
			// someone already getting back on their feet doesn't need another rune
			return IsDown(a) && a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth) < 0.5f * MaxValue(a, RE::ActorValue::kHealth);
		}

		RE::Actor* WhoIsDown(RE::Actor* a_zeus)
		{
			if (NeedsHelp(a_zeus)) {
				return a_zeus;
			}
			std::vector<RE::Actor*> down;
			for (auto a : Nearby()) {
				if (InParty(a, a_zeus) && NeedsHelp(a)) {
					down.push_back(a);
				}
			}
			RE::Actor* best = nullptr;  // the one with the most fallen friends within reach of the rune
			int        most = 0;
			for (auto a : down) {
				int n = 0;
				for (auto b : down) {
					n += Dist2D(a->GetPosition(), b->GetPosition()) <= kRadius;
				}
				if (n > most) {
					most = n, best = a;
				}
			}
			return best;
		}
	}

	void Tick(float a_dt)
	{
		if (a_dt <= 0.0f || a_dt > 0.5f) {
			return;
		}
		auto zeus = FindZeus();
		if (Usable(zeus) && zeus->IsPlayerTeammate()) {
			Magicka(zeus, a_dt);
		}
		if (g_cast.active) {
			Run(a_dt);
			return;
		}
		g_settingsAge += a_dt;
		g_scan += a_dt;
		if (g_scan < kScanEvery) {
			return;
		}
		g_scan = 0.0f;
		if (g_settingsAge > 5.0f) {
			g_settings = LoadSettings();
			g_settingsAge = 0.0f;
		}
		if (!g_settings.enabled || !Usable(zeus) || !zeus->IsPlayerTeammate()) {
			return;
		}
		auto target = WhoIsDown(zeus);
		if (!target || !target->GetParentCell()) {
			return;
		}
		auto  av = zeus->AsActorValueOwner();
		float cost = g_settings.cost * MaxValue(zeus, RE::ActorValue::kMagicka);
		float have = av->GetActorValue(RE::ActorValue::kMagicka);
		if (have + 0.5f < cost) {
			return;
		}
		av->DamageActorValue(RE::ActorValue::kMagicka, cost);
		logs::info("{} is down; Zeus spends {:.0f} of {:.0f} magicka", target->GetDisplayFullName(), cost, have);
		Begin(zeus, target->GetPosition(), target->GetParentCell(), g_settings);
	}

	void Reset()
	{
		// a load or a new game already threw the old world away, so only forget it
		g_cast = {};
		g_settingsAge = 1e9f;
		g_scan = 0.0f;
	}

	void DataLoaded()
	{
		auto src = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(kSndCharge);
		if (!src || !src->soundDescriptor) {
			return;
		}
		auto from = static_cast<RE::BGSStandardSoundDef*>(src->soundDescriptor);
		for (auto id : { kWhoosh, kTwinkle }) {
			auto form = Form<RE::BGSSoundDescriptorForm>(id);
			if (form && form->soundDescriptor) {
				auto to = static_cast<RE::BGSStandardSoundDef*>(form->soundDescriptor);
				to->category = from->category;
				to->outputModel = from->outputModel;
			} else {
				logs::error("sound {:X} is missing", id);
			}
		}
	}

	void TestCast()
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->GetParentCell()) {
			return;
		}
		if (g_cast.active) {
			Finish();
		}
		auto zeus = FindZeus();
		Begin(Usable(zeus) ? zeus : nullptr, player->GetPosition(), player->GetParentCell(), LoadSettings());
	}
}
