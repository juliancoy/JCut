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
            "batucada", "pagode", "maxixe_choro",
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


if __name__ == "__main__":
    unittest.main()
