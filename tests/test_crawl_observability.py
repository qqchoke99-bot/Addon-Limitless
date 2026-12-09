"""Independent trial event attribution and source wiring, synthetic logs only."""
from pathlib import Path
import unittest
from test_crawl_probe_summary import SUMMARY


def event(kind, ms=1000, **fields):
    row = dict(event=kind, revision=1, trySequence=1, clientTick=10, world=1,
               runtime=55, localMonotonicMs=ms)
    row.update(fields)
    return "[crawl-trial] " + " ".join(f"{k}={v}" for k, v in row.items())


def key(**fields):
    row = dict(down="true", enabled="true", eligible="true", conflict="false", modifiers=0,
               textboxFocused="false", inGameplay="true", pending="enter", **{"scope.valid": "true"})
    row.update(fields)
    return event("key-event", 1100, **row)


class CrawlObservabilityTests(unittest.TestCase):
    def render(self, *rows):
        out = []
        SUMMARY.summarize([event("try", action="on", enabled="true"), *rows], out.append)
        return "\n".join(out)

    def test_key_never_arrived(self):
        self.assertIn("trial=no-injection reason=key-not-reached-module", self.render(event("summary", injected=0)))

    def test_gate_components(self):
        for fields, reason in ((dict(conflict="true"), "conflict"),
                               (dict(modifiers=4), "modifiers"),
                               (dict(textboxFocused="true"), "textboxFocused"),
                               (dict(inGameplay="false"), "inGameplay")):
            with self.subTest(reason=reason):
                self.assertIn("trial=no-injection reason=eligible=false:" + reason,
                              self.render(key(eligible="false", **fields)))

    def test_all_scope_components(self):
        for reason in ("world", "actor", "client", "sender", "subId", "gameplay", "alive", "spectator"):
            self.assertIn("trial=no-injection reason=scope-invalid:" + reason,
                          self.render(key(**{"scope.valid": "false", "scopeInvalid": reason})))

    def test_sender_subclient_native_stop_and_non_auth(self):
        for reason in ("scope-mismatch", "sender-mismatch", "subId-mismatch", "nativeStop-deferred", "non-auth-input"):
            self.assertIn("trial=no-injection reason=" + reason,
                          self.render(key(), event("skip", 1200, reason=reason)))

    def test_scope_clear_after_pending(self):
        self.assertIn("trial=no-injection reason=scope-invalid:alive",
                      self.render(key(), event("skip", 1200, reason="scope-invalid", scopeInvalid="alive")))

    def test_release_gate_can_clear_pending_before_a_packet(self):
        text = self.render(key(), event("key-event", 1200, down="false", enabled="true", eligible="false",
                                       textboxFocused="true", inGameplay="true", modifiers=0, pending="none"))
        self.assertIn("trial=no-injection reason=eligible=false:textboxFocused:cleared-on-later-key-event", text)

    def test_no_pending(self):
        self.assertIn("trial=no-injection reason=no-pending", self.render(key(pending="none")))

    def test_no_auth_observation_is_not_server_rejection(self):
        text = self.render(key())
        self.assertIn("trial=no-injection reason=pending-without-auth-input-evidence", text)
        self.assertNotIn("trial=rejected", text)
        self.assertNotIn("trial=inconclusive", text)

    def test_actual_injection_without_diag_is_inconclusive_acceptance(self):
        text = self.render(key(), event("inject", 1200, request="enter", packetInputTick=100, subId=0))
        self.assertNotIn("trial=no-injection", text)
        self.assertIn("trial=inconclusive", text)

    def test_release_does_not_create_a_second_request(self):
        text = self.render(key(), key(down="false"))
        self.assertEqual(1, text.count("trial=no-injection"))

    def test_timestamp_order_and_ansi(self):
        text = self.render("\x1b[32m" + event("skip", 1300, reason="sender-mismatch") + "\x1b[0m", key())
        self.assertLess(text.index("event=key-event"), text.index("event=skip"))
        self.assertIn("trial=no-injection reason=sender-mismatch", text)

    def test_suppression_is_explicit(self):
        self.assertIn("warning=logs-suppressed", self.render(key(), event("summary", 1500, suppressed=100)))

    def test_suppressed_injections_are_not_claimed_absent(self):
        text = self.render(key(), event("summary", 1500, suppressed=100, injected=10))
        self.assertNotIn("trial=no-injection", text)
        self.assertIn("trial=inconclusive reason=injection-records-suppressed", text)

    def test_repeated_down_does_not_split_pending_request(self):
        text = self.render(key(edge="true"), event("key-event", 1150, down="true", edge="false"),
                           event("inject", 1200, request="enter", packetInputTick=100, subId=0))
        self.assertNotIn("trial=no-injection", text)

    def test_repeated_on_separates_revisions(self):
        text = self.render(event("summary", 1050, injected=0), event("try", 1200, action="on", revision=2),
                           event("key-event", 1300, revision=2, down="true", enabled="true", eligible="false", conflict="true"))
        self.assertEqual(2, text.count("trial=no-injection"))

    def test_static_wiring_does_not_add_decision_or_game_writes(self):
        root = Path(__file__).resolve().parents[1]
        trial = (root / "src-client/client/CrawlTrial.cpp").read_text(encoding="utf-8")
        shooter = (root / "src-client/client/gameplay/ClientShooter.cpp").read_text(encoding="utf-8")
        self.assertIn("!conflict && modifiers==0 && !textboxFocused && gameplay", shooter)
        self.assertIn("{conflict,modifiers,textboxFocused,gameplay}", shooter)
        self.assertIn("crawltrial::tick(event.level()", shooter)
        self.assertRegex(trial, r"void tick\([^\n]*\) \{\s*if \(!enabled.load\(std::memory_order_relaxed\)\) return;")
        self.assertIn("auto request=trial.inject(scope,", trial)
        self.assertIn("t::apply(auth.mInputData->mContainer,request);", trial)
        self.assertIn("p->isCrawling()", trial)
        for forbidden in ("LL_TYPE_INSTANCE_HOOK", "setActorFlag(", "PlayerActionComponent", "sendToServer("):
            self.assertNotIn(forbidden, trial)
        for name in ("key-event", "inject", "skip", "trial-state", "summary"):
            self.assertIn('"' + name + '"', trial)

    def test_oracle_is_frozen_0463_source(self):
        root = Path(__file__).resolve().parents[1]
        current = (root / "src/gun/CrawlTrial.h").read_text(encoding="utf-8")
        oracle = (root / "tests/CrawlTrialOracle0463.h").read_text(encoding="utf-8")
        self.assertEqual(current.strip(), oracle.replace("namespace crawl_oracle_0463 {", "namespace tacz::gun::crawltrial {").strip())

    def test_window_starts_on_player_not_empty_server_tick(self):
        root = Path(__file__).resolve().parents[1]
        source = (root / "src-server/server/CrawlProbe.cpp").read_text(encoding="utf-8")
        begin = source[source.index("void beginTick("):source.index("void tick(")]
        self.assertIn("budget.clock.origin && !budget.advanceTime", begin)
        self.assertIn("waitingForPlayer", source)
        client = (root / "src-client/client/CrawlProbe.cpp").read_text(encoding="utf-8")
        self.assertNotIn("budget.advance(frames++", client)
        self.assertIn("diagFramesRemaining=unavailable(time-window)", client)


if __name__ == "__main__":
    unittest.main()
