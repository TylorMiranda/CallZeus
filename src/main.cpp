#include "pch.h"
#include "mending.h"
#include "thunder.h"
#include "zeus.h"

// zeusthunder: casts the Thunder Rune 10 m in front of you (ignores conditions; still hits only enemies).
// zeusheal: casts the Mending Rune under you (ignores conditions and magicka).

namespace
{
	// Debug-only engine commands; the first ones present are repurposed. CallZeus.dll takes them from the other end.
	constexpr std::array<std::string_view, 5> kDonors{ "ShowRenderPasses", "DumpTexturePalette", "ToggleMemStats", "TestCode", "TestSeenData" };

	void Say(const char* a_text)
	{
		if (auto console = RE::ConsoleLog::GetSingleton()) {
			console->Print("%s", a_text);
		}
	}

	bool ZeusThunder(const RE::SCRIPT_PARAMETER*, RE::SCRIPT_FUNCTION::ScriptData*, RE::TESObjectREFR*, RE::TESObjectREFR*, RE::Script*, RE::ScriptLocals*, double&, std::uint32_t&)
	{
		thunder::TestCast();
		Say("Thunder Rune!");
		return true;
	}

	bool ZeusHeal(const RE::SCRIPT_PARAMETER*, RE::SCRIPT_FUNCTION::ScriptData*, RE::TESObjectREFR*, RE::TESObjectREFR*, RE::Script*, RE::ScriptLocals*, double&, std::uint32_t&)
	{
		mending::TestCast();
		Say("Mending Rune!");
		return true;
	}

	using Exec = bool (*)(const RE::SCRIPT_PARAMETER*, RE::SCRIPT_FUNCTION::ScriptData*, RE::TESObjectREFR*, RE::TESObjectREFR*, RE::Script*, RE::ScriptLocals*, double&, std::uint32_t&);

	void Register()
	{
		struct Cmd { const char* name; const char* help; Exec fn; };
		std::array<Cmd, 2> cmds{ { { "ZeusThunder", "Test-casts Zeus's Thunder Rune in front of you", &ZeusThunder }, { "ZeusHeal", "Test-casts Zeus's Mending Rune under you", &ZeusHeal } } };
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

	struct PlayerUpdate
	{
		static void thunk(RE::PlayerCharacter* a_this, float a_delta)
		{
			func(a_this, a_delta);
			thunder::Tick(a_delta);
			mending::Tick(a_delta);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			logs::info("Warband - Zeus: {}, Zeus Magic plugin: {}", zeus::Loaded(zeus::kWarbandZeus), zeus::Loaded(zeus::kMagic));
			mending::DataLoaded();
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			thunder::Reset();
			mending::Reset();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			thunder::Reset();
			mending::Reset();
			zeus::CleanAfterLoad();
			break;
		default:
			break;
		}
	}
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	logs::info("ZeusMagic 1.0.0 loading on Skyrim {}", a_skse->RuntimeVersion().string());
	Register();

	REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[0] };
	PlayerUpdate::func = vtbl.write_vfunc(0xAD, PlayerUpdate::thunk);

	auto ser = SKSE::GetSerializationInterface();
	ser->SetUniqueID('ZMAG');
	ser->SetSaveCallback(zeus::Save);
	ser->SetLoadCallback(zeus::Load);
	ser->SetRevertCallback(zeus::Revert);
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
