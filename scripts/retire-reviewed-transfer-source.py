"""Archive the reviewed second-realm legacy source from a verified stopped save."""
import hashlib
import json
import os
import sys
import time
from pathlib import Path

USER = "zcj_Tom"
ID = "6pmrk1kjy664"
OP = "d2b797b36a050b6791758ed9fdd10f2fe411cadb9bd245a76a462cf25a73929f"

def encoded(value):
    return json.dumps(value, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode()

def digest(data):
    return hashlib.sha256(data).hexdigest()

def store(path, data):
    with path.open("xb") as out:
        out.write(data)
        out.flush()
        os.fsync(out.fileno())
    if digest(path.read_bytes()) != digest(data):
        raise ValueError("Archive or candidate readback mismatch")

def transform(db):
    receipt = db["accountTransferOutgoing"][OP]
    if (receipt.get("state"), receipt.get("delivered"), receipt.get("user"), receipt.get("realm")) != ("transferred", True, ID, "1"):
        raise ValueError("Migration receipt no longer matches the reviewed transfer")
    current = db["users"]["zcjTom"]
    if not current.get("id") or current["id"] == ID or current["id"] not in db["players"]:
        raise ValueError("Current account identity or progress missing")
    account = db["users"].get(USER)
    if receipt.get("sourceDeleted"):
        if account or ID in db["players"] or ID in db["accountTransferUsers"] or not receipt.get("archiveSha256"):
            raise ValueError("Incomplete prior retirement")
        return None
    lock = db["accountTransferUsers"][ID]
    if not account or account.get("id") != ID or account.get("username") != USER or account.get("admin") or (lock.get("state"), lock.get("operation")) != ("transferred", OP):
        raise ValueError("Legacy source identity or transfer lock mismatch")
    snapshot = dict(ok=True, operation=OP, account=account, progress=db["players"][ID],
                    migration=receipt.copy(), transferUser=lock, guilds={}, forgeClaims={}, ownedSkins={}, sessions={})
    for name, guild in list(db.get("guilds", {}).items()):
        members = guild.get("memberUsernames", [])
        if USER.lower() not in [m.lower() for m in members]:
            continue
        snapshot["guilds"][name] = json.loads(encoded(guild))
        members[:] = [m for m in members if m.lower() != USER.lower()]
        if not members:
            del db["guilds"][name]
            continue
        if guild.get("leaderUsername", "").lower() == USER.lower():
            guild["leaderUsername"] = members[0]
        saved = guild.pop("deputyUsernames", None)
        legacy = guild.pop("deputyUsername", "")
        names = {m.lower(): m for m in members if m.lower() != guild["leaderUsername"].lower()}
        deputies = dict.fromkeys(names[m.lower()] for m in (saved if isinstance(saved, list) else [legacy])
                                if m.lower() in names)
        if deputies:
            guild["deputyUsernames"] = list(deputies)[:199]
    for name, row in db.get("hyperForges", {}).items():
        if row.get("owner") == ID:
            snapshot["forgeClaims"][name] = row.copy()
            row.update(owner="", protectedUntil=0, abandonedBy=ID)
    for name, row in db.get("customSkins", {}).items():
        if row.get("ownerId") == ID:
            snapshot["ownedSkins"][name] = row.copy()
            row["ownerId"] = ""
    for token, session in list(db["sessions"].items()):
        if session.get("userId") == ID:
            snapshot["sessions"][token] = db["sessions"].pop(token)
    del db["users"][USER], db["players"][ID], db["accountTransferUsers"][ID]
    archive = encoded(snapshot)
    receipt.update(sourceDeleted=True, archiveSha256=digest(archive))
    return archive

def verify_installed(source, live, archive_file):
    original = json.loads(source.read_bytes())
    db = json.loads(live.read_bytes())
    prior = original["accountTransferOutgoing"][OP]
    receipt = db["accountTransferOutgoing"][OP]
    expected_sha = digest(archive_file.read_bytes())
    if receipt != dict(prior, sourceDeleted=True, archiveSha256=expected_sha):
        raise ValueError("Installed transfer receipt does not match the verified stop")
    if USER in db["users"] or ID in db["players"] or ID in db["accountTransferUsers"]:
        raise ValueError("Retired account is still present")
    if any(s.get("userId") == ID for s in db["sessions"].values()):
        raise ValueError("Retired account session remains")
    if any(USER.lower() in [m.lower() for m in g.get("memberUsernames", [])] for g in db["guilds"].values()):
        raise ValueError("Retired account remains on a guild roster")
    name = "zcjTom"
    active = original["users"][name]["id"]
    if active == ID or db["users"][name] != original["users"][name]:
        raise ValueError("Current role identity changed")
    old_progress = original["players"][active].copy()
    live_progress = db["players"][active].copy()
    # This deployment pauses the live drop-bonus clock for every eligible player.
    old_progress.pop("dailyDropBonus", None)
    live_progress.pop("dailyDropBonus", None)
    # The server refreshes lastSeenAt for held Hyper petals on save.
    held = {key[6:] for key, count in old_progress.get("inventory", {}).get("apex", {}).items()
            if key.startswith("petal_") and type(count) is int and count > 0}
    held.update(slot["petalType"] for slot in old_progress.get("loadout", [])
                if isinstance(slot, dict) and slot.get("rarity") == "apex" and "petalType" in slot)
    latest = int(time.time() * 1000) + 60000
    for petal in held:
        before = old_progress.get("hyperHistory", {}).get(petal, {})
        after = live_progress.get("hyperHistory", {}).get(petal, {})
        previous, current = before.get("lastSeenAt"), after.get("lastSeenAt")
        if type(previous) in (int, float) and type(current) in (int, float) and previous <= current <= latest:
            after["lastSeenAt"] = previous
    if live_progress != old_progress:
        raise ValueError("Current role progress changed during maintenance")
    print("PASS installed legacy retirement, current role, transfer receipt and archive")

def main(source, expected, archive, candidate):
    data = source.read_bytes()
    if digest(data) != expected:
        raise ValueError("Stopped save checksum mismatch")
    db = json.loads(data)
    snapshot = transform(db)
    if snapshot is None:
        print(json.dumps(dict(alreadyDeleted=True, archiveSha256=db["accountTransferOutgoing"][OP]["archiveSha256"])))
        return
    store(archive, snapshot)
    output = encoded(db)
    store(candidate, output)
    print(json.dumps(dict(sourceSHA256=expected, candidateSHA256=digest(output), archiveSha256=digest(snapshot))))

if __name__ == "__main__":
    if sys.argv[1] == "--verify-installed":
        verify_installed(*(Path(arg) for arg in sys.argv[2:]))
    else:
        main(Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3]), Path(sys.argv[4]))
