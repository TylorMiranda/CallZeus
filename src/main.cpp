#include "pch.h"

// callzeus: brings Zeus to the player.
//  - Warband + "Warband - Zeus.esp": moves Warband's own dog (your follower, persistent reference 0x93F in Warband.esp).
//  - Otherwise "Zeus Test.esp": moves the test dog if he is already in the world, or places him next to you.

namespace
{
	constexpr std::string_view kWarband = "Warband.esp";
	constexpr std::string_view kWarbandZeus = "Warband - Zeus.esp";
	constexpr RE::FormID       kWarbandDogRef = 0x00093F;

	constexpr std::string_view kZeusTest = "Zeus Test.esp";
	constexpr RE::FormID       kTestDogNPC = 0x000803;

	// Debug-only engine commands; the first one present is repurposed as callzeus.
	constexpr std::array<std::string_view, 6> kDonors{ "ToggleHeapTracking", "TestSeenData", "TestCode", "ToggleMemStats", "DumpTexturePalette", "ShowRenderPasses" };

	void Say(const char* a_text)
	{
		if (auto console = RE::ConsoleLog::GetSingleton()) {
			console->Print("%s", a_text);
		}
	}

	bool IsLoaded(RE::TESDataHandler* a_dh, std::string_view a_name)
	{
		return a_dh->LookupLoadedModByName(a_name) || a_dh->LookupLoadedLightModByName(a_name);
	}

	RE::Actor* FindActor(RE::TESNPC* a_base)
	{
		auto procs = RE::ProcessLists::GetSingleton();
		if (!procs) {
			return nullptr;
		}
		for (auto* list : { &procs->highActorHandles, &procs->middleHighActorHandles, &procs->middleLowActorHandles, &procs->lowActorHandles }) {
			for (auto& handle : *list) {
				auto actor = handle.get();
				if (actor && actor->GetActorBase() == a_base && !actor->IsDead()) {
					return actor.get();
				}
			}
		}
		return nullptr;
	}

	void Bring(RE::TESObjectREFR* a_ref, RE::PlayerCharacter* a_player)
	{
		if (a_ref->IsDisabled()) {
			a_ref->Enable(false);
		}
		a_ref->MoveTo(a_player);
	}

	bool CallZeus(const RE::SCRIPT_PARAMETER*, RE::SCRIPT_FUNCTION::ScriptData*, RE::TESObjectREFR*, RE::TESObjectREFR*, RE::Script*, RE::ScriptLocals*, double&, std::uint32_t&)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto dh = RE::TESDataHandler::GetSingleton();
		if (!player || !dh) {
			return true;
		}

		if (IsLoaded(dh, kWarband) && IsLoaded(dh, kWarbandZeus)) {
			if (auto dog = dh->LookupForm<RE::TESObjectREFR>(kWarbandDogRef, kWarband)) {
				Bring(dog, player);
				Say("Zeus is here.");
				return true;
			}
		}

		if (IsLoaded(dh, kZeusTest)) {
			if (auto npc = dh->LookupForm<RE::TESNPC>(kTestDogNPC, kZeusTest)) {
				if (auto actor = FindActor(npc)) {
					Bring(actor, player);
				} else {
					player->PlaceObjectAtMe(npc, false);
				}
				Say("Zeus is here.");
				return true;
			}
		}

		Say("callzeus: Zeus isn't installed. Enable \"Warband - Zeus.esp\" (with Warband) or \"Zeus Test.esp\".");
		return true;
	}

	using Exec = bool (*)(const RE::SCRIPT_PARAMETER*, RE::SCRIPT_FUNCTION::ScriptData*, RE::TESObjectREFR*, RE::TESObjectREFR*, RE::Script*, RE::ScriptLocals*, double&, std::uint32_t&);

	void Register()
	{
		struct Cmd { const char* name; const char* help; Exec fn; };
		std::array<Cmd, 1> cmds{ { { "CallZeus", "Brings Zeus to you", &CallZeus } } };
		std::size_t        next = 0;
		for (auto name : kDonors) {
			if (next == cmds.size()) {
				break;
			}
			auto cmd = RE::SCRIPT_FUNCTION::LocateConsoleCommand(name);
			if (!cmd) {
				continue;
			}
			logs::info("{} registered in place of the unused command {}", cmds[next].name, name);
			cmd->functionName = cmds[next].name;
			cmd->shortName = "";
			cmd->helpString = cmds[next].help;
			cmd->referenceFunction = false;
			cmd->SetParameters();
			cmd->executeFunction = cmds[next].fn;
			cmd->conditionFunction = nullptr;
			cmd->editorFilter = false;
			cmd->invalidatesCellList = false;
			++next;
		}
		if (next < cmds.size()) {
			logs::error("not enough unused console command slots ({} of {})", next, cmds.size());
		}
	}
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	logs::info("CallZeus 1.2.0 loading on Skyrim {}", a_skse->RuntimeVersion().string());
	Register();
	return true;
}
