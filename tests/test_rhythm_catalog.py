import json
import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]
CATALOG = ROOT / "assets" / "rhythm_patterns.json"


class RhythmCatalogTest(unittest.TestCase):
    def setUp(self):
        self.catalog = json.loads(CATALOG.read_text(encoding="utf-8"))
        self.patterns = {pattern["id"]: pattern for pattern in self.catalog["patterns"]}

    def test_canonical_families_are_present(self):
        required = {
            "disco", "house", "rock_and_roll", "clave_son_3_2",
            "kpanlogo", "agbadza", "afrobeat", "amapiano", "gqom", "kwaito",
            "samba", "bossa_nova", "baiao", "maracatu", "frevo", "forro_xote",
            "partido_alto", "samba_reggae", "ijexa_afoxe", "coco", "carimbo",
            "batucada", "pagode", "maxixe_choro", "katz_808_afro",
            "touhou_reverse_funk", "monk_pluck_house",
        }
        self.assertEqual(set(), required - self.patterns.keys())

    def test_patterns_are_bounded_and_playable(self):
        self.assertEqual("jcut_rhythm_catalog_v1", self.catalog["schema"])
        self.assertEqual([-0.95, 0.95], self.catalog["swing_range"])
        for pattern in self.patterns.values():
            steps_per_bar = pattern["steps_per_bar"]
            self.assertGreaterEqual(pattern["default_bpm"], 30)
            self.assertLessEqual(pattern["default_bpm"], 300)
            self.assertTrue(pattern["tracks"])
            for track in pattern["tracks"].values():
                self.assertTrue(track["steps"])
                self.assertTrue(all(0 <= step < steps_per_bar for step in track["steps"]))
                for key in ("active_sections", "mute_sections"):
                    if key in track:
                        self.assertTrue(all(isinstance(section, int) and section >= 0
                                            for section in track[key]))

    def test_arrangements_are_bounded_and_reference_known_instruments(self):
        for pattern in self.patterns.values():
            arrangement = pattern.get("arrangement")
            if not arrangement:
                continue
            steps_per_bar = pattern["steps_per_bar"]
            section_bars = arrangement["section_bars"]
            self.assertGreaterEqual(section_bars, 1)
            self.assertLessEqual(section_bars, 64)
            sections = arrangement["sections"]
            self.assertGreaterEqual(len(sections), 2)
            track_names = set(pattern["tracks"].keys())
            sfx_names = {
                "reverse_cymbal", "riser", "downlifter", "impact",
                "orchestra_hit", "vocal_katz", "zap", "tom_high", "snare",
            }
            for section in sections:
                for muted in section.get("mute", []):
                    self.assertIn(muted, track_names)
                for instrument, multiplier in section.get("velocity_multipliers", {}).items():
                    self.assertIn(instrument, track_names)
                    self.assertGreaterEqual(multiplier, 0)
                for event in section.get("events", []):
                    self.assertIn("instrument", event)
                    self.assertIn(event["instrument"], track_names | sfx_names)
                    self.assertGreaterEqual(event.get("bar_offset", 0), 0)
                    self.assertLess(event.get("bar_offset", 0), section_bars)
                    steps = event.get("steps", [event.get("step")])
                    self.assertTrue(all(isinstance(step, int) and 0 <= step < steps_per_bar
                                        for step in steps))
                    self.assertGreaterEqual(event.get("velocity", 0.8), 0)


if __name__ == "__main__":
    unittest.main()
