#pragma once

// Thunder Rune: Zeus's lightning crowd-control spell.
namespace thunder
{
	void Install();         // per-frame hook
	void Reset();           // on load / new game
	void TestCast();        // zeusthunder console command
}
