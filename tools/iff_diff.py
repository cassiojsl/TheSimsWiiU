"""What a replacement .iff changes against the game's own file: chunk by chunk (added, removed, changed), with the
routines' instructions, the object definitions' fields, the interaction tables' entries and the strings spelled out.
For reading a community fix before doing it in the engine (the files themselves are never shipped).

usage: python -I tools/iff_diff.py <replacement.iff | archive.far> <game dir>
  A .far is taken apart and each file in it compared. The game's file of the same name is looked for among the
  game dir's loose files and inside its .far archives (the last one found in the order the game reads them wins
  is not attempted: every match is listed, the first compared)."""
import os
import struct
import sys

PRIMS = ["sleep", "generic call", "expression", "find best interaction", "grab", "drop", "change suit", "refresh",
         "random number", "?9", "?10", "get distance to", "get direction to", "push interaction",
         "find best object for function", "breakpoint", "find location for", "idle for input", "remove object instance",
         "?19", "run functional tree", "?21", "look towards", "play sound", "old relationship", "transfer funds",
         "relationship", "goto relative", "run tree by name", "set motive deltas", "syslog", "set to next",
         "test object type", "?33", "?34", "special effect", "dialog private", "test sim interacting with",
         "dialog global", "dialog semiglobal", "?40", "set balloon headline", "create object instance", "drop onto",
         "animate", "goto routing slot", "snap", "reach", "stop all sounds", "notify out of idle", "change action string",
         "token operations"]
OBJD = """StackSize BaseGraphicID NumGraphics BhavMain BhavGardening TreeTableID InteractionGroupID ObjectType MasterID
SubIndex BhavWashHands AnimationTableID GUID1 GUID2 Disabled BhavPortal Price BodyStringID SlotID BhavAllowIntersection
UsesFnTable BitField1 BhavPrepareFood BhavCookFood BhavPlaceSurface BhavDispose BhavEat BhavPickupFromSlot BhavWashDish
BhavEatSurface BhavSit BhavStand SalePrice InitialDepreciation DailyDepreciation SelfDepreciating DepreciationLimit
RoomFlags FunctionFlags CatalogStringsID Global BhavInit BhavPlace BhavUserPickup WallStyle BhavLoad BhavUserPlace
ObjectVersion BhavRoomChange MotiveEffectsID BhavCleanup BhavLevelInfo CatalogID BhavServingSurface LevelOffset Shadow
NumAttributes BhavClean BhavQueueSkipped FrontDirection BhavWallAdjacencyChanged MyLeadObject DynamicSpriteBaseId
NumDynamicSprites ChairEntryFlags TileWidth LotCategories BuildModeType OriginalGUID1 OriginalGUID2 SuitGUID1 SuitGUID2
BhavPickup ThumbnailGraphic ShadowFlags FootprintMask BhavDynamicMultiTileUpdate ShadowBrightness BhavRepair
WallStyleSpriteID RatingHunger RatingComfort RatingHygiene RatingBladder RatingEnergy RatingFun RatingRoom
RatingSkillFlags NumTypeAttributes MiscFlags TypeAttrGUID1 TypeAttrGUID2 FunctionSubsort DTSubsort KeepBuying
VacationSubsort ResetLotAction CommunitySubsort DreamFlags RenderFlags VitaboyFlags STSubsort MTSubsort""".split()


def chunks(data):
    out = {}
    off = 64
    while off + 76 <= len(data):
        typ = data[off:off + 4].decode('latin-1')
        size, cid, flags = struct.unpack_from('>IHH', data, off + 4)
        label = data[off + 12:off + 76].split(b'\0')[0].decode('latin-1')
        if size < 76:
            break
        out[(typ, cid)] = (label, data[off + 76:off + size])
        off += size
    return out


def far_files(path):
    d = open(path, 'rb').read()
    if d[:8] != b'FAR!byAZ':
        return {}
    moff = struct.unpack_from('<I', d, 12)[0]
    n = struct.unpack_from('<I', d, moff)[0]
    o = moff + 4
    out = {}
    for _ in range(n):
        size, _size2, off, nl = struct.unpack_from('<IIII', d, o)
        name = d[o + 16:o + 16 + nl].decode('latin-1')
        o += 16 + nl
        out[name.replace('\\', '/').split('/')[-1].lower()] = d[off:off + size]
    return out


def bhav(body):
    sig = struct.unpack_from('<H', body, 0)[0]
    if sig in (0x8000, 0x8001):
        count = struct.unpack_from('<H', body, 2)[0]
        at, args, local = 12, 4, 0
    elif sig == 0x8002:
        count = struct.unpack_from('<H', body, 2)[0]
        args, local = body[5], struct.unpack_from('<H', body, 6)[0]
        at = 12
    elif sig == 0x8003:
        args, local = body[3], body[4]
        count = struct.unpack_from('<I', body, 9)[0]
        at = 13
    else:
        return None
    rows = []
    for i in range(count):
        op, t, f = struct.unpack_from('<HBB', body, at + i * 12)
        rows.append((op, t, f, body[at + i * 12 + 4:at + i * 12 + 12]))
    return args, local, rows


def bhav_text(parsed, names):
    args, local, rows = parsed
    out = []
    for i, (op, t, f, operand) in enumerate(rows):
        what = PRIMS[op] if op < len(PRIMS) else ('call %d "%s"' % (op, names.get(op, '?')) if op >= 256 else 'op %d' % op)
        def to(v):
            return {253: 'error', 254: 'true', 255: 'false'}.get(v, str(v))
        out.append('%3d  %-34s [%s]  T:%s F:%s' % (i, what, operand.hex(' '), to(t), to(f)))
    return out


def strings(body):
    """STR# / CTSS, the first language set only (formats -1, -2, -3, -4 pascal or zero-ended)."""
    try:
        fmt = struct.unpack_from('<h', body, 0)[0]
        out = []
        if fmt == 0:
            n = struct.unpack_from('<H', body, 2)[0]
            o = 4
            for _ in range(n):
                ln = body[o]
                out.append(body[o + 1:o + 1 + ln].decode('latin-1'))
                o += 1 + ln
        elif fmt in (-1, -2):
            n = struct.unpack_from('<H', body, 2)[0]
            o = 4
            for _ in range(n):
                for k in range(1 if fmt == -1 else 2):
                    e = body.index(b'\0', o)
                    if k == 0:
                        out.append(body[o:e].decode('latin-1'))
                    o = e + 1
        elif fmt == -3:
            n = struct.unpack_from('<H', body, 2)[0]
            o = 4
            for _ in range(n):
                lang = body[o]
                o += 1
                e = body.index(b'\0', o)
                s = body[o:e].decode('latin-1')
                o = e + 1
                e = body.index(b'\0', o)
                o = e + 1
                if lang == 1:
                    out.append(s)
        elif fmt == -4:
            sets = body[2]
            o = 3
            for k in range(sets):
                n = struct.unpack_from('<H', body, o)[0]
                o += 2
                for _ in range(n):
                    o += 1
                    for part in range(2):
                        ln = body[o]
                        o += 1
                        if ln > 127:
                            ln = (ln & 127) | (body[o] << 7)
                            o += 1
                        if part == 0 and k == 0:
                            out.append(body[o:o + ln].decode('latin-1'))
                        o += ln
        return out
    except Exception:   # noqa: BLE001
        return None


def game_file(game, name):
    found = []
    for base, _dirs, files in os.walk(game):
        for f in files:
            low = f.lower()
            if low == name:
                found.append((os.path.join(base, f), open(os.path.join(base, f), 'rb').read()))
            elif low.endswith('.far'):
                try:
                    inner = far_files(os.path.join(base, f))
                except Exception:   # noqa: BLE001
                    inner = {}
                if name in inner:
                    found.append((os.path.join(base, f) + ':' + name, inner[name]))
    return found


def compare(name, new, game):
    found = game_file(game, name.lower())
    print('=' * 100)
    print('%s: %d bytes; the game has it in: %s' % (name, len(new), '; '.join('%s (%d bytes)' % (p[len(game):].lstrip('\\/'), len(d)) for p, d in found) or 'NOWHERE (a new file)'))
    if not found:
        a = {}
    else:
        a = chunks(found[0][1])
    b = chunks(new)
    names_a = {cid: label for (typ, cid), (label, _) in a.items() if typ == 'BHAV'}
    names_b = {cid: label for (typ, cid), (label, _) in b.items() if typ == 'BHAV'}
    for key in sorted(set(a) | set(b)):
        typ, cid = key
        if key not in a:
            label, body = b[key]
            print('  + %s %d "%s" (%d bytes) ADDED' % (typ, cid, label, len(body)))
            if typ == 'BHAV' and bhav(body):
                for line in bhav_text(bhav(body), names_b):
                    print('        ' + line)
            if typ in ('STR#', 'CTSS') and strings(body) is not None:
                for i, s in enumerate(strings(body)):
                    print('        %d: %s' % (i, s[:110]))
            continue
        if key not in b:
            print('  - %s %d "%s" REMOVED' % (typ, cid, a[key][0]))
            continue
        (la, da), (lb, db) = a[key], b[key]
        if da == db:
            continue
        print('  * %s %d "%s"%s: %d -> %d bytes' % (typ, cid, lb, '' if la == lb else ' (was "%s")' % la, len(da), len(db)))
        if typ == 'BHAV' and bhav(da) and bhav(db):
            ta, tb = bhav_text(bhav(da), names_a), bhav_text(bhav(db), names_b)
            import difflib
            for line in difflib.unified_diff(ta, tb, lineterm='', n=1):
                if not line.startswith(('---', '+++')):
                    print('        ' + line)
        elif typ == 'OBJD':
            fa = struct.unpack_from('<%dH' % ((len(da) - 4) // 2), da, 4)
            fb = struct.unpack_from('<%dH' % ((len(db) - 4) // 2), db, 4)
            for i in range(max(len(fa), len(fb))):
                va = fa[i] if i < len(fa) else None
                vb = fb[i] if i < len(fb) else None
                if va != vb:
                    print('        field %d %s: %s -> %s' % (i, OBJD[i] if i < len(OBJD) else '?', va, vb))
        elif typ in ('STR#', 'CTSS') and strings(da) is not None and strings(db) is not None:
            sa, sb = strings(da), strings(db)
            for i in range(max(len(sa), len(sb))):
                va = sa[i] if i < len(sa) else None
                vb = sb[i] if i < len(sb) else None
                if va != vb:
                    print('        %d: %r -> %r' % (i, va, vb))
        else:
            diff = [i for i in range(min(len(da), len(db))) if da[i] != db[i]]
            print('        %d bytes differ, the first at %s: %s -> %s' % (len(diff), diff[:6], da[diff[0]:diff[0] + 24].hex(' ') if diff else '', db[diff[0]:diff[0] + 24].hex(' ') if diff else ''))


def main():
    path, game = sys.argv[1], sys.argv[2]
    if path.lower().endswith('.far'):
        for name, data in sorted(far_files(path).items()):
            compare(name, data, game)
    else:
        compare(os.path.basename(path), open(path, 'rb').read(), game)


main()
