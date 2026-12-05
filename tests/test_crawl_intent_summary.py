import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location("intent_summary", Path(__file__).resolve().parents[1] / "scripts/summarize-crawl-probe.py")
summary = importlib.util.module_from_spec(spec)
spec.loader.exec_module(summary)


def row(event, tick, **fields):
    values = dict(side="server", event=event, world=1, runtime=55, dim=0, subId=0,
                  sequence=1, serverTick=tick, suppressed=0)
    values.update(fields)
    return "[crawl-intent] " + " ".join(f"{key}={value}" for key, value in values.items())


class IntentSummaryTests(unittest.TestCase):
    def verdict(self, lines):
        output = []
        summary.intent_events(lines, output.append)
        return "\n".join(output)

    def test_held_requires_twenty_consecutive_readbacks(self):
        lines = [row("readback", t, nextTickCrawl="true") for t in range(10, 30)]
        self.assertIn("intent=held", self.verdict(lines))
        self.assertNotIn("intent=held", self.verdict(lines[:-1]))

    def test_engine_clear_even_with_successful_rewrite(self):
        lines = [row("execute", 10, write="true", after="true"),
                 row("readback", 11, nextTickCrawl="false"),
                 row("execute", 11, write="true", after="true")]
        self.assertIn("intent=cleared-by-engine", self.verdict(lines))

    def test_checks_rejected(self):
        self.assertIn("intent=rejected-by-checks reason=gun-policy", self.verdict([row("reject", 10, reason="gun-policy")]))

    def test_no_server_intent(self):
        self.assertIn("intent=no-intent", self.verdict([]))
        self.assertIn("reason=no-server-evidence", self.verdict([row("send", 1, side="client")]))

    def test_gap_is_not_held(self):
        lines = [row("readback", t * 2, nextTickCrawl="true") for t in range(40)]
        self.assertNotIn("intent=held", self.verdict(lines))

    def test_dimension_and_sequence_are_not_combined(self):
        lines = [row("readback", t, nextTickCrawl="true", dim=t // 10, sequence=t // 5) for t in range(40)]
        self.assertNotIn("intent=held", self.verdict(lines))

    def test_suppression_warns_without_inventing_a_result(self):
        result = self.verdict([row("state", 40, desired="true", nativeCrawl="true", heldTicks=40, suppressed=20)])
        self.assertNotIn("intent=held", result)
        self.assertIn("warning=logs-suppressed", result)

    def test_missing_readback_does_not_become_false(self):
        self.assertNotIn("intent=cleared-by-engine", self.verdict([row("readback", 11, nextTickCrawl="unavailable")]))


if __name__ == "__main__":
    unittest.main()
