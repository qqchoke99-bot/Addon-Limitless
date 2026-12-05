"""Synthetic crawlprobe parser/alignment checks. Run with Python 3."""
import importlib.util
from pathlib import Path
import unittest
import re

SPEC = importlib.util.spec_from_file_location("crawl_probe_summary", Path(__file__).resolve().parents[1] / "scripts" / "summarize-crawl-probe.py")
SUMMARY = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SUMMARY)


def row(side="server", kind="state", seq=1, tick=10, **fields):
    values = dict(side=side, phase="pre-native-subTick" if side == "server" else "frame-tick-snapshot", world=1, life=1,
                  dim=0, runtime=55, subId=0, revision=1, sequence=seq, localMonotonicMs=1000,
                  serverTick=700 if side == "server" else "unavailable", clientCompletedTick=100 if side == "client" else "unavailable",
                  packetInputTick=tick, currentUpdateTick=tick if side == "server" else "unavailable", replayTick="unavailable")
    values.update(fields)
    return f"[crawl-probe-{kind}] " + " ".join(f"{k}={v}" for k, v in values.items())


class CrawlSummaryTests(unittest.TestCase):
    def render(self, rows):
        output = []
        SUMMARY.summarize(rows, output.append, context=2)
        return "\n".join(output)

    def sample(self):
        rows = []
        for side in ("client", "server"):
            rows += [row(side, seq=1, crawl="false", swim="false", sneak="false", actionsRaw="0"*39, aabbHeight="1.8", eyeFromAabbMin="1.62"),
                     row(side, "input", seq=2, tick=11, phase="send-post" if side == "client" else "received-pre-native", start="true", stop="false"),
                     row(side, seq=3, tick=12, crawl="true", swim="false", sneak="false", actionsRaw="0"*39, aabbHeight="0.6", eyeFromAabbMin="0.4", currentStart="true"),
                     row(side, "summary", seq=4, tick="unavailable", phase="summary", attempted=3, emitted=3, suppressed=0, dropped=0)]
        return rows

    def test_ansi_parse_align_and_labels(self):
        text = self.render(["unrelated"] + ["\x1b[32m[INFO] " + r + "\x1b[0m" for r in self.sample()])
        self.assertIn("malformed=0", text)
        self.assertIn("complete=True", text)
        self.assertIn("candidate=prediction-request-confirmation", text)
        self.assertIn("candidate=transient-actions-unobserved", text)
        self.assertIn("packetInputTick=11 side=server", text)
        self.assertNotIn("packetInputTick=700", text)
        self.assertIn("labels=candidates-only", text)

    def test_unavailable_never_becomes_false_or_tick(self):
        rows = self.sample()
        rows += [row(seq=5, tick="unavailable", crawl="false", swim="false", sneak="true", actionsRaw="unavailable")]
        text = self.render(rows)
        self.assertIn("unaligned=", text)
        self.assertIn("aabbHeight=unavailable", text)
        self.assertNotIn("candidate=request-refusal", text)
        self.assertIsNone(SUMMARY.number("unavailable"))
        self.assertIsNone(SUMMARY.tick(dict(packetInputTick="unavailable", serverTick="12")))

    def test_scopes_revisions_and_runtimes_do_not_merge(self):
        text = self.render(self.sample() + [row(seq=9, life=2, crawl="true")])
        self.assertIn("ambiguousScope=True", text)
        self.assertNotIn("candidate=prediction-request-confirmation", text)
        rows = self.sample() + [r.replace("revision=1", "revision=2").replace("runtime=55", "runtime=99") for r in self.sample()]
        text = self.render(rows)
        self.assertIn("revision=1 runtime=55", text)
        self.assertIn("revision=2 runtime=99", text)

    def test_loss_and_malformed_make_window_incomplete(self):
        rows = [r.replace("suppressed=0", "suppressed=8") for r in self.sample()]
        rows += ["[crawl-probe-state] side=server crawl=true"]
        text = self.render(rows)
        self.assertIn("complete=False", text)
        self.assertIn("malformed=1", text)
        self.assertIn("candidate=insufficient-positive-control", text)
        self.assertNotIn("candidate=server-recompute", text)

    def test_eight_candidate_labels_have_limits(self):
        self.assertEqual(8, len(SUMMARY.LABELS))
        for support, cannot in SUMMARY.LABELS.values():
            self.assertTrue(support)
            self.assertTrue(cannot)
        self.assertIn("insufficient-positive-control", self.render([]))

    def test_refusal_requires_typed_owner_metadata(self):
        records, _ = SUMMARY.parse([row("server", "input", phase="received-pre-native", start="true"),
                                   row(seq=2, crawl="false", aabbHeight="1.8"), row(seq=3, phase="actor-data-send", metadataCrawl="false", ownerRuntime=55, packetRuntime=99)])
        self.assertNotIn("request-refusal", SUMMARY.candidates(records, records[1], records[1], True))
        records[-1]["packetRuntime"] = "55"
        self.assertIn("request-refusal", SUMMARY.candidates(records, records[1], records[1], True))

    def test_remaining_candidate_conditions_and_no_fabricated_evidence(self):
        records, _ = SUMMARY.parse([
            row(seq=1, crawl="true", swim="false", sneak="false", unblockedStand="false", currentStart="false", aabbHeight="0.6", eyeFromAabbMin="0.4"),
            row(seq=2, tick=11, crawl="false", swim="false", sneak="false", unblockedStand="true", currentStart="false", aabbHeight="0.6", eyeFromAabbMin="0.4"),
            row("server", "input", seq=3, phase="received-pre-native", start="false", stop="true"),
            row(seq=4, phase="actor-data-send", ownerRuntime=55, packetRuntime=55, metadataCrawl="true"),
            row("client", seq=1, crawl="true", swim="false", sneak="false"),
        ])
        tags = SUMMARY.candidates(records, records[0], records[1], True)
        self.assertIn("automatic-stand", tags)
        self.assertIn("blocked-stop", tags)
        self.assertIn("geometry-prediction-gap", tags)
        self.assertNotIn("server-recompute", tags)  # stop explains this exit
        entering = dict(records[1], crawl="true")
        standing = dict(records[0], crawl="false")
        self.assertIn("server-recompute", SUMMARY.candidates(records, standing, entering, True))
        self.assertNotIn("server-recompute", SUMMARY.candidates(records, records[0], records[1], False))
        records[3]["metadataCrawl"] = "unavailable"
        self.assertNotIn("blocked-stop", SUMMARY.candidates(records, records[0], records[1], True))

    def test_production_observers_gate_before_component_lock_or_allocation(self):
        root = Path(__file__).resolve().parents[1]
        entries = {
            "src-client/client/CrawlProbe.cpp": ("tick", "frame", "input", "packet", "clear"),
            "src-server/server/CrawlProbe.cpp": ("beginTick", "tick", "received", "erase", "clear"),
        }
        for filename, functions in entries.items():
            source = (root / filename).read_text(encoding="utf-8")
            for name in functions:
                match = re.search(r"void " + name + r"\([^\n]*\)\s*\{([^\n]*)\n([^\n]*)", source)
                self.assertIsNotNone(match, (filename, name))
                self.assertIn("if (!enabled.load(std::memory_order_relaxed)) return;", match.group(2), (filename, name))
            self.assertNotIn("LL_TYPE_INSTANCE_HOOK", source)
            self.assertNotIn("LL_STATIC_HOOK", source)
            self.assertNotIn("setActorFlag(", source)
            self.assertNotIn("sendToServer(", source)

    def test_prediction_requires_matching_sent_tick_and_complete_counts(self):
        rows = self.sample()
        unmatched = [r.replace("packetInputTick=11", "packetInputTick=13") if "side=client" in r else r for r in rows]
        self.assertNotIn("candidate=prediction-request-confirmation", self.render(unmatched))
        pre_only = [r.replace("phase=send-post", "phase=send-pre") for r in rows]
        self.assertNotIn("candidate=prediction-request-confirmation", self.render(pre_only))
        incomplete = [r.replace("attempted=3", "attempted=unavailable") for r in rows]
        text = self.render(incomplete)
        self.assertIn("complete=False", text)
        self.assertNotIn("candidate=prediction-request-confirmation", text)
        self.assertIn("candidate=insufficient-positive-control", text)


if __name__ == "__main__":
    unittest.main()
