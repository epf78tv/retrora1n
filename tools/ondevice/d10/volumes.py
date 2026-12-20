from contextlib import contextmanager
import copy
import hashlib
import plistlib
from pathlib import Path, PurePosixPath
import tarfile
import tempfile

from . import overlay

class Volume:

    def __init__(self, source, data):
        self.source = source
        self.files = {}
        self.omit = set()
        for entry in source:
            path = PurePosixPath(entry.name)
            if (not entry.isfile() or path.is_absolute() or ".." in path.parts
                    or path.as_posix() != entry.name or not path.parts):
                raise ValueError(f"Unexpected overlay member: {entry.name}")
            if path.is_relative_to("private/var") != data:
                continue
            if data:
                path = path.relative_to("private/var")
            if not path.parts or path.as_posix() in self.files:
                raise ValueError(f"Invalid overlay destination: {path}")
            self.files[path.as_posix()] = entry

    def append(self, dest):
        existing = {PurePosixPath(m.name): m.isdir() for m in dest.getmembers()}
        for name, entry in self.files.items():
            path = PurePosixPath(name)
            if path in existing:
                raise ValueError(f"Duplicate destination: {name}")
            for parent in reversed(path.parents):
                if parent in existing:
                    if not existing[parent]:
                        raise ValueError(f"Refusing to write through a link or file: {parent}")
                    continue
                directory = tarfile.TarInfo(f"./{parent}")
                directory.type, directory.mode = tarfile.DIRTYPE, 0o755
                dest.addfile(directory)
                existing[parent] = True
            item = copy.copy(entry)
            item.name = f"./{name}"
            with self.source.extractfile(entry) as stream:
                dest.addfile(item, stream)
            existing[path] = False

SSH_JOB = "Library/LaunchDaemons/com.openssh.sshd.plist"
KNOWN_JOBS = {
    "4b025bf9c9d841bfdcb3e041668317965cc8ddafb48d82b496b40e1659659d6c",
    "a4c6fe2763fd7c9f00bf8a6b7deb843310e1ed437b0a18f02d3792dcc5fe7967",
}

def services(stage, archive):
    omit = {str(p.relative_to(stage)) for p in (stage / "private/etc/ssh").glob("ssh_host_*")}
    jobs = [stage / SSH_JOB, stage / "System" / SSH_JOB]
    present = [p for p in jobs if p.exists() or p.is_symlink()]
    if not present:
        return omit
    for path in present:
        if path.is_symlink() or hashlib.sha256(path.read_bytes()).hexdigest() not in KNOWN_JOBS:
            raise ValueError(f"Review custom SSH job before building: {path}")
    for name in ("usr/sbin/sshd", "usr/bin/ssh-keygen", "private/etc/ssh/sshd_config", "bin/bash"):
        if not (stage / name).is_file():
            raise ValueError(f"Incomplete OpenSSH stage: {name}")
    config = (stage / "private/etc/ssh/sshd_config").read_text()
    if any(line.split()[0].lower() in ("listenaddress", "include") for line in config.splitlines()
           if line.strip()):
        raise ValueError("Review custom SSH listen addresses or includes")
    helper = "usr/libexec/skeuse-start-ssh"
    job = dict(Label="com.openssh.sshd", KeepAlive=True, RunAtLoad=True, ThrottleInterval=30,
               EnvironmentVariables={"DYLD_INSERT_LIBRARIES": ""},
               ProgramArguments=["/bin/sh", "/" + helper])
    overlay.add(archive, "System/" + SSH_JOB, plistlib.dumps(job))
    overlay.add(archive, helper, (overlay.HERE / "start-ssh").read_bytes(), 0o755)
    return omit | {SSH_JOB}

@contextmanager
def prepare(stage, donor, destination):
    destination = Path(destination).absolute()
    for tree in (stage, donor):
        if destination.resolve().is_relative_to(Path(tree).resolve()):
            raise ValueError("Choose an output directory outside both input trees")
    if destination.exists() or destination.is_symlink():
        raise FileExistsError(f"Choose a new output directory: {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as scratch:
        payload = Path(scratch) / "hardware.tar"
        overlay.build(Path(stage), Path(donor), payload)
        with tarfile.open(payload, "a") as archive:
            omit = services(Path(stage), archive)
        result = Path(scratch) / "volumes"
        with tarfile.open(payload, "r:") as source:
            root = Volume(source, data=False)
            root.omit = omit
            yield result, root, Volume(source, data=True)
        result.rename(destination)
