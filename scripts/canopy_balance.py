"""Convert authored Tree Sea base values to shipped stats before rarity scaling."""

_SCALES = {
    "damage": 1.50, "clawCritDamage": 1.50,
    "health": 1.35,
    "poison": 1.30, "burnPerSecond": 1.30,
    "burstHeal": 1.25, "passiveHeal": 1.25, "passivePetalHeal": 1.25,
    "burstShield": 1.25, "burstMana": 1.25, "passiveMana": 1.25,
}


def balanced_petals(authored):
    """Always start from the habitat pack, never from already scaled petals.json."""
    result = {}
    for key, source in authored.items():
        row = source.copy()
        for field, scale in _SCALES.items():
            if field in row:
                value = round(row[field] * scale, 8)
                row[field] = int(value) if value.is_integer() else value
        result[key] = row
    return result
