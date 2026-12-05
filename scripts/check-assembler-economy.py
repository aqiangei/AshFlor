"""Check all same-tier NPC conversions against an exact positive-value witness.

Checking the witness needs only Python's standard library. Regenerating one
requires scipy: --write-certificate PATH. A witness proves that conversions
cannot yield a component-wise material gain; it does not measure combat power,
drop scarcity, shops, crafting probabilities, or external player trades.
"""
import argparse
import json
from fractions import Fraction
from pathlib import Path


def conversion_rows(mobs, include_previews=False, petals=None):
    rows = []
    for mob_id, mob in mobs.items():
        for index, recipe in enumerate(mob.get("npc", {}).get("recipes", [])):
            label = f"{mob_id}[{index}]"
            preview = recipe.get("previewOnly", False)
            if not isinstance(preview, bool):
                raise ValueError(f"{label}: previewOnly must be boolean")
            if preview and not include_previews:
                continue
            if recipe.get("outputRarity") is not None:
                raise ValueError(f"{label}: cross-tier conversion requires a separate model")
            row = {}
            for key, sign in (("from", -1), ("to", 1)):
                stacks = recipe[key]
                if not isinstance(stacks, list):
                    stacks = [stacks]
                if not stacks:
                    raise ValueError(f"{label}: empty {key}")
                for stack in stacks:
                    petal = stack if isinstance(stack, str) else stack["petal"]
                    count = 1 if isinstance(stack, str) else stack.get("count", 1)
                    if not isinstance(petal, str) or not petal:
                        raise ValueError(f"{label}: invalid petal")
                    if type(count) is not int or not 1 <= count <= 1000000:
                        raise ValueError(f"{label}: invalid count for {petal}")
                    if petals is not None and not preview and petal not in petals:
                        raise ValueError(f"{label}: enabled recipe has missing petal {petal}")
                    row[petal] = row.get(petal, 0) + sign * count
            rows.append((label, row))
    if not rows:
        raise ValueError("No conversions checked")
    return rows


def check_witness(rows, values):
    weights = {key: Fraction(value) for key, value in values.items()}
    for label, row in rows:
        for item in row:
            if item not in weights or weights[item] <= 0:
                raise ValueError(f"{label}: missing positive value for {item}")
        gain = sum((weights[item] * count for item, count in row.items()), Fraction())
        if gain > 0:
            raise ValueError(f"{label}: conversion increases certified value by {gain}")
    return weights


def solve_witness(rows):
    from scipy.optimize import linprog
    items = sorted({item for _, row in rows for item in row})
    matrix = [[row.get(item, 0) for item in items] for _, row in rows]
    result = linprog([1] * len(items), A_ub=matrix, b_ub=[0] * len(rows),
                     bounds=(1, None), method="highs")
    if not result.success:
        raise ValueError("No positive-value witness: investigate a material-gain cycle; "
                         + result.message)
    values = {item: str(Fraction(float(value)).limit_denominator(1000000))
              for item, value in zip(items, result.x)}
    # The floating-point solver is only a proposal. Acceptance uses exact rationals.
    check_witness(rows, values)
    return values


def main():
    root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mobs", type=Path, default=root / "data/mobs.json")
    parser.add_argument("--petals", type=Path, default=root / "data/petals.json")
    parser.add_argument("--certificate", type=Path,
                        default=root / "scripts/assembler-economy-values.json")
    parser.add_argument("--include-previews", action="store_true")
    parser.add_argument("--write-certificate", type=Path)
    args = parser.parse_args()
    try:
        rows = conversion_rows(json.loads(args.mobs.read_text(encoding="utf-8-sig")),
                               args.include_previews,
                               json.loads(args.petals.read_text(encoding="utf-8-sig")))
        if args.write_certificate:
            values = solve_witness(rows)
            args.write_certificate.write_text(json.dumps(values, indent=2) + "\n", encoding="utf-8")
        else:
            values = json.loads(args.certificate.read_text(encoding="utf-8-sig"))
        check_witness(rows, values)
        print(f"PASS: {len(rows)} conversions, "
              f"{len({item for _, row in rows for item in row})} materials; exact positive-value witness")
    except (ValueError, KeyError, TypeError, OSError) as error:
        parser.exit(1, f"FAIL: {error}\n")


if __name__ == "__main__":
    main()
