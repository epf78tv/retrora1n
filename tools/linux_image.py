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
    for path, prefix in tars:
        tf = tarfile.open(path)
        held.append(tf)
        for m in tf:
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
                if m.islnk():

                    tgt = tf.getmember(m.linkname) if m.linkname in tf.getnames() else None
                    mm = tgt if tgt is not None else m
                else:
                    mm = m
                w.add(n, "f", stat.S_IFREG | perm, m.uid, m.gid, m.mtime, size=mm.size,
                      src=(lambda t=tf, x=mm: t.extractfile(x)))
            else:
                log("skipping special file " + n)
    return held
