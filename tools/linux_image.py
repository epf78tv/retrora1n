import io
import stat
import tarfile

def _norm(name, prefix):
    n = name[2:] if name.startswith("./") else name
    n = n.rstrip("/")
    n = "" if n == "." else n
    if prefix:
        n = (prefix + "/" + n) if n else prefix
    return n

def _regular_member(member, targets, positions):
    seen = set()
    while member.islnk():
        if id(member) in seen:
            raise ValueError(f"Circular archive hardlink: {member.name}")
        seen.add(id(member))
        candidates = targets.get(member.linkname)
        if not candidates:
            raise ValueError(f"Missing archive hardlink target: {member.linkname}")
        position = positions[id(member)]
        member = next((target for target in reversed(candidates)
                       if positions[id(target)] < position), candidates[0])
    if not member.isreg():
        raise ValueError(f"Archive hardlink target is not a regular file: {member.name}")
    return member

def fill(w, tars, overrides=None, log=print):
    overrides = overrides or {}
    held = []
    try:
        for path, prefix in tars:
            tf = tarfile.open(path)
            held.append(tf)
            members = tf.getmembers()
            positions = {id(m): i for i, m in enumerate(members)}
            targets = {}
            for m in members:
                targets.setdefault(m.name, []).append(m)
            for m in members:
                n = _norm(m.name, prefix)
                perm = m.mode & 0o7777
                if m.isdir():
                    w.add(n, "d", stat.S_IFDIR | perm, m.uid, m.gid, m.mtime)
                elif m.issym():
                    w.add(n, "l", stat.S_IFLNK | perm, m.uid, m.gid, m.mtime, target=m.linkname)
                elif m.isreg() or m.islnk():
                    if n in overrides:
                        data = overrides[n]
                        w.add(n, "f", stat.S_IFREG | perm, m.uid, m.gid, m.mtime, size=len(data), src=(lambda d=data: io.BytesIO(d)))
                        continue
                    mm = _regular_member(m, targets, positions) if m.islnk() else m
                    w.add(n, "f", stat.S_IFREG | perm, m.uid, m.gid, m.mtime, size=mm.size,
                          src=(lambda t=tf, x=mm: t.extractfile(x)))
                else:
                    log("skipping special file " + n)
    except BaseException:
        for tf in held:
            tf.close()
        raise
    return held
