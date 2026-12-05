import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location("economy", Path(__file__).with_name("check-assembler-economy.py"))
economy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(economy)


def recipe(inputs, outputs, **extra):
    return {"from": [{"petal": key, "count": count} for key, count in inputs],
            "to": [{"petal": key, "count": count} for key, count in outputs], **extra}


def rows(*recipes):
    return economy.conversion_rows({"machine": {"npc": {"recipes": recipes}}})


class EconomyTests(unittest.TestCase):
    def test_approved_moon_cost_and_return(self):
        safe = rows(recipe([("rock", 20)], [("moon", 1)]),
                    recipe([("moon", 1)], [("rock", 15)]))
        economy.check_witness(safe, {"moon": "20", "rock": "1"})

    def test_original_thirty_rock_return_is_rejected(self):
        unsafe = rows(recipe([("rock", 20)], [("moon", 1)]),
                      recipe([("moon", 1)], [("rock", 30)]))
        with self.assertRaises(ValueError):
            economy.check_witness(unsafe, {"moon": "20", "rock": "1"})

    def test_cross_machine_cycle_with_multi_output_is_rejected(self):
        data = {"one": {"npc": {"recipes": [recipe([("a", 1)], [("b", 1)])]}},
                "two": {"npc": {"recipes": [recipe([("b", 1)], [("a", 1), ("c", 1)])]}}}
        with self.assertRaises(ValueError):
            economy.check_witness(economy.conversion_rows(data), {"a": "1", "b": "1", "c": "1"})

    def test_all_inputs_and_outputs_count_including_duplicate_stacks(self):
        data = rows(recipe([("a", 1), ("a", 2)], [("b", 1), ("c", 2)]))
        economy.check_witness(data, {"a": "1", "b": "1", "c": "1"})

    def test_exact_arithmetic_rejects_tiny_gain(self):
        with self.assertRaises(ValueError):
            economy.check_witness(rows(recipe([("a", 1)], [("b", 1)])),
                                  {"a": "1", "b": "10000000000000001/10000000000000000"})

    def test_unvalued_new_material_fails_closed(self):
        with self.assertRaises(ValueError):
            economy.check_witness(rows(recipe([("a", 1)], [("new", 1)])), {"a": "1"})

    def test_zero_negative_and_boolean_counts_rejected(self):
        for count in (0, -1, True, 1.5, 1000001):
            with self.subTest(count=count), self.assertRaises(ValueError):
                rows(recipe([("a", count)], [("b", 1)]))

    def test_cross_tier_rejected(self):
        with self.assertRaises(ValueError):
            rows(recipe([("a", 1)], [("b", 1)], outputRarity="unique"))

    def test_missing_petal_blocks_activation_but_preview_can_be_audited(self):
        data = {"machine": {"npc": {"recipes": [recipe([("a", 1)], [("new", 1)])]}}}
        with self.assertRaises(ValueError):
            economy.conversion_rows(data, petals={"a": {}})
        data["machine"]["npc"]["recipes"][0]["previewOnly"] = True
        self.assertEqual(len(economy.conversion_rows(data, True, {"a": {}})), 1)

    def test_zero_valuation_cannot_hide_free_output(self):
        with self.assertRaises(ValueError):
            economy.check_witness(rows(recipe([("a", 1)], [("a", 1), ("b", 1)])),
                                  {"a": "1", "b": "0"})


if __name__ == "__main__":
    unittest.main()
