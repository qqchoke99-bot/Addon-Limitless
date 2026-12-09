"""Synthetic injection evidence and production wiring; no live game required."""
from pathlib import Path
import unittest
from test_crawl_probe_summary import SUMMARY, row


def sample(first=1, clear=None, end=45, hold=False):
    lines = [row(seq=1, tick=99, serverTick=9, crawl="false"),
             row("client", "input", seq=2, tick=100, phase="send-post", start="true", stop="false",
                 tryInjected="true", tryRequest="enter", tryRevision=3, trySequence=1, tryHold=str(hold).lower()),
             row("server", "input", seq=2, tick=100, phase="received-pre-native", start="true", stop="false")]
    for i in range(end + 1):
        crawl = first is not None and i >= first and (clear is None or i < clear)
        lines.append(row(seq=i+3, tick=100+i, serverTick=10+i, crawl=str(crawl).lower()))
    for side in ("client", "server"):
        lines.append(row(side, "summary", seq=1000, phase="summary", tick="unavailable", attempted=50, emitted=50, suppressed=0, dropped=0))
    return lines


class CrawlTrialSummaryTests(unittest.TestCase):
    def render(self, lines):
        out = []
        SUMMARY.summarize(lines, out.append)
        return "\n".join(out)

    def test_acceptance_and_exact_twenty_tick_boundary(self):
        self.assertIn("trial=accepted-held", self.render(sample(first=1, end=21)))
        self.assertIn("heldServerTicks=20", self.render(sample(first=1, end=21)))
        self.assertIn("trial=inconclusive", self.render(sample(first=1, end=20)))

    def test_clear_within_two_and_intermediate_duration(self):
        self.assertIn("trial=accepted-cleared", self.render(sample(first=1, clear=3)))
        self.assertIn("heldServerTicks=2", self.render(sample(first=1, clear=3)))
        self.assertIn("trial=inconclusive", self.render(sample(first=1, clear=4)))

    def test_rejection_requires_full_wait(self):
        self.assertIn("trial=rejected", self.render(sample(first=None)))
        self.assertIn("trial=inconclusive", self.render(sample(first=None, end=39)))

    def test_missing_received_send_post_and_start_cannot_pass(self):
        for omitted in ("phase=received-pre-native", "phase=summary"):
            self.assertIn("trial=inconclusive", self.render([r for r in sample() if omitted not in r]))
        self.assertNotIn("trial=accepted-held", self.render([r.replace("phase=send-post", "phase=send-pre") for r in sample()]))
        self.assertIn("trial=inconclusive", self.render([r.replace("start=true", "start=false") for r in sample()]))

    def test_loss_gaps_replay_and_initial_crawl_are_inconclusive(self):
        mutations = [
            [r.replace("dropped=0", "dropped=1") for r in sample()],
            [r for r in sample() if "serverTick=12 " not in r],
            [r.replace("packetInputTick=103", "packetInputTick=101") for r in sample()],
            [r.replace("crawl=false", "crawl=true") if "serverTick=9 " in r else r for r in sample()],
            sample() + ["[crawl-probe-state] side=server"],
        ]
        for lines in mutations:
            self.assertIn("trial=inconclusive", self.render(lines))

    def test_hold_grouped_by_request_and_exit_bounds_measurement(self):
        lines = sample(hold=True)
        lines.append(row("client", "input", seq=3, tick=101, phase="send-post", start="true", stop="false",
                         tryInjected="true", tryRequest="enter", tryRevision=3, trySequence=1, tryHold="true"))
        text = self.render(lines)
        self.assertEqual(1, text.count("trial=accepted-held"))
        lines.append(row("client", "input", seq=4, tick=105, phase="send-post", tryInjected="true", tryRequest="exit", tryRevision=3, trySequence=2))
        self.assertIn("trial=inconclusive", self.render(lines))

    def test_independent_probe_revisions_and_life_are_not_equated(self):
        lines = [r.replace("revision=1", "revision=7") if "side=server" in r else r for r in sample()]
        self.assertIn("trial=accepted-held", self.render(lines))
        lines = [r.replace("life=1", "life=2") if "side=server" in r and "[crawl-probe-summary]" in r else r for r in lines]
        self.assertIn("trial=inconclusive", self.render(lines))
        # A duplicated receive with another scope must never be guessed as a match.
        lines.append(row("server", "input", tick=100, phase="received-pre-native", life=3, start="true", stop="false"))
        self.assertIn("trial=inconclusive", self.render(lines))

    def test_unavailable_late_acceptance_and_foreign_runtime_are_inconclusive(self):
        lines = [r.replace("crawl=true", "crawl=unavailable") if "serverTick=12 " in r else r for r in sample()]
        self.assertIn("trial=inconclusive", self.render(lines))
        self.assertIn("trial=inconclusive", self.render(sample(first=41, end=65)))
        lines = [r.replace("runtime=55", "runtime=99") if "phase=received-pre-native" in r else r for r in sample()]
        self.assertIn("trial=inconclusive", self.render(lines))

    def test_stale_false_current_update_before_acceptance_does_not_claim_consumption(self):
        lines = [r.replace("packetInputTick=100", "packetInputTick=99") if "serverTick=10 " in r else r for r in sample()]
        self.assertIn("trial=accepted-held", self.render(lines))
        lines = [r.replace("packetInputTick=101", "packetInputTick=99") if "serverTick=11 " in r else r for r in lines]
        self.assertIn("trial=inconclusive", self.render(lines))

    def test_two_c_requests_in_same_revision_are_not_collapsed(self):
        lines = sample()
        extra = [r.replace("packetInputTick=100", "packetInputTick=200").replace("trySequence=1", "trySequence=3")
                 for r in sample() if "side=client" in r and "phase=send-post" in r]
        lines.extend(extra)
        text = self.render(lines)
        self.assertEqual(2, text.count("trial="))
        self.assertIn("trySequence=3", text)

    def test_production_wiring_and_disabled_early_returns(self):
        root = Path(__file__).resolve().parents[1]
        trial = (root / "src-client/client/CrawlTrial.cpp").read_text(encoding="utf-8")
        aim = (root / "src-client/client/gameplay/ClientAim.cpp").read_text(encoding="utf-8")
        shooter = (root / "src-client/client/gameplay/ClientShooter.cpp").read_text(encoding="utf-8")
        self.assertIn("std::atomic<bool> enabled{false}", trial)
        for name in ("refresh", "clear", "key", "inject"):
            import re
            self.assertRegex(trial, r"void " + name + r"\([^\n]*\) \{\s*if \(!enabled.load\(std::memory_order_relaxed\)\) return;")
        hook = aim[aim.index("LL_TYPE_INSTANCE_HOOK(AimSprintPacket"):aim.index("LL_TYPE_INSTANCE_HOOK(AimSprintState")]
        self.assertLess(hook.index("crawltrial::inject("), hook.index("crawlprobe::packet("))
        self.assertLess(hook.index("crawltrial::inject("), hook.index("origin(packet)"))
        self.assertIn("packet.getId()!=MinecraftPacketIds::PlayerAuthInputPacket", trial)
        for check in ("shooter::ownsClient", "player->isAlive()", "player->isDead()", "player->isSpectator()", "getScreenName()", "GetForegroundWindow()"):
            self.assertIn(check, trial)
        self.assertIn("unloadKey.matches(key,modifiers)", shooter)
        self.assertIn("meleeKey.enabled && meleeKey.matches(key,modifiers)", shooter)
        focus = shooter[shooter.index("void inputFocusLost() {"):shooter.index("void inventoryAction(")]
        self.assertIn("crawltrial::clear();", focus)
        for forbidden in ("LL_TYPE_INSTANCE_HOOK", "LL_STATIC_HOOK", "setActorFlag(", "PlayerActionComponent", "sendToServer("):
            self.assertNotIn(forbidden, trial)


if __name__ == "__main__":
    unittest.main()
