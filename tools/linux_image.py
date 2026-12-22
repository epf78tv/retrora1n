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

def fill(w, tars, overrides=None, log=print):
    overrides = overrides or {}
    held = []
    try:
        for path, prefix in tars:
            tf = tarfile.open(path)
            held.append(tf)
            by_name = {}
            for m in tf:
                by_name[m.name] = m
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
                    mm = by_name.get(m.linkname, m) if m.islnk() else m
                    w.add(n, "f", stat.S_IFREG | perm, m.uid, m.gid, m.mtime, size=mm.size,
                          src=(lambda t=tf, x=mm: t.extractfile(x)))
                else:
                    log("skipping special file " + n)
    except BaseException:
        for tf in held:
            tf.close()
        raise
    return held
