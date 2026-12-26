from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile

from hardware import CACHE, JOBS, relink_helper

ONDEVICE = Path(__file__).with_name("ondevice")
COMMCENTER = "System/Library/Frameworks/CoreTelephony.framework/Support/CommCenter"
BUNDLES = "System/Library/Carrier Bundles/iPhone"
SHIM = "usr/lib/libSkeuSECC10Shim.dylib"
PROGRAMS = {
    "skeuse_xpc6launch": "skeuse_cc_launch",
    "service.plist": "skeuse_cc_service.plist",
    **{name: name for name in ("skeuse_ccwait", "skeuse_ccstart.sh", "skeuse_ccstart.plist",
                               "skeuse_data", "com.skeuse.data.plist", "skeuse-cellular")},
}
EXTENSIONS = ("SkeuseCTShared", "SkeuseCTSignal", "SkeuseCTSMS")

# The iOS 10 CommCenter only answers clients holding these grants.
FINE_GRAINED = "com.apple.CommCenter.fine-grained"
CLIENTS = {
    "System/Library/CoreServices/SpringBoard.app/SpringBoard": ["spi"],
    "System/Library/PrivateFrameworks/ApplePushService.framework/apsd": ["spi"],
    "System/Library/PrivateFrameworks/AssistantServices.framework/assistantd": ["spi"],
    "System/Library/PrivateFrameworks/IMCore.framework/imagent.app/imagent": ["spi", "notify-all"],
    "Applications/MobileMail.app/MobileMail": ["spi"],
    "Applications/MobilePhone.app/MobilePhone": ["spi"],
    "Applications/MobileSMS.app/MobileSMS": ["spi"],
    "Applications/Preferences.app/Preferences": ["spi"],
    "usr/libexec/UserEventAgent": ["spi"],
    "usr/libexec/locationd": ["spi"],
    "usr/libexec/networkd": ["spi"],
}

# SecTaskLoadEntitlements has a 4 KiB buffer, CommCenter's entitlements need more. Make it 6 KiB.
ENTITLEMENT_BUFFER = (
    (0x2E8F990, "adf5815d", "adf5c15d"),
    (0x2E8FA10, "4ff48050", "4ff4c050"),
    (0x2EBE098, "4ff48053", "4ff4c053"),
    (0x2EBE0C0, "b1f5805f", "b1f5c05f"),
    (0x2EBE0C6, "40f6fc71", "41f2fc71"),
)

def entitlements(path):
    dump = subprocess.run(["codesign", "-d", "--entitlements", ":-", str(path)],
                          capture_output=True, check=True)
    return plistlib.loads(dump.stdout)

def authorize(path, grants, scratch):
    wanted = entitlements(path)
    if FINE_GRAINED in wanted:
        raise ValueError(f"unexpected CommCenter grants: {path}")
    wanted[FINE_GRAINED] = grants
    # codesign would seal the whole .app if it signed the program in place.
    copy, plist = scratch / path.name, scratch / "entitlements.plist"
    shutil.copyfile(path, copy)
    plist.write_bytes(plistlib.dumps(wanted))
    subprocess.run(["codesign", "-f", "-s", "-", "--preserve-metadata=identifier",
                    "--entitlements", str(plist), str(copy)],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if entitlements(copy) != wanted:
        raise ValueError(f"entitlements were not kept: {path}")
    shutil.copyfile(copy, path)

def patch_cache(path):
    with path.open("r+b") as stream:
        for offset, old, new in ENTITLEMENT_BUFFER:
            stream.seek(offset)
            if stream.read(4).hex() != old:
                raise ValueError(f"unexpected bytes in {path} at {offset:#x}")
            stream.seek(offset)
            stream.write(bytes.fromhex(new))

def install(source, target):
    shutil.copyfile(source, target)
    target.chmod(0o644 if target.suffix == ".plist" else 0o755)

def add_cellular(stage, donor):
    with tempfile.TemporaryDirectory() as folder:
        built = Path(folder)
        subprocess.run(["bash", str(ONDEVICE / "cellular/build.sh")], cwd=built, check=True)
        for name, target in PROGRAMS.items():
            install(built / name, stage / "usr/libexec" / target)
        install(built / Path(SHIM).name, stage / SHIM)
        extensions = stage / "usr/share/skeuse/cellular"
        extensions.mkdir()
        for name in EXTENSIONS:
            for suffix in (".dylib", ".plist"):
                install(built / (name + suffix), extensions / (name + suffix))
        for name, grants in CLIENTS.items():
            authorize(stage / name, grants, built)

    commcenter = stage / "usr/libexec/skeuse_commcenter10"
    relink_helper(donor / COMMCENTER, commcenter, "/" + SHIM, ONDEVICE / "macho64_relink.py")
    if entitlements(commcenter) != entitlements(donor / COMMCENTER):
        raise ValueError("CommCenter entitlements were not kept")

    # The release only has the iPhone SE's bundles, and leftovers fail the iOS 10 signature check.
    shutil.rmtree(stage / BUNDLES)
    shutil.copytree(donor / BUNDLES, stage / BUNDLES, symlinks=True, copy_function=shutil.copyfile)

    patch_cache(stage / (CACHE + "armv7s"))
    # Only the iOS 6 securityd should open the keychain, skeuse-cellular refuses to run beside this one.
    job = "com.skeuse.securityd10.plist"
    (stage / JOBS / job).rename(stage / ".skeuse_backup/disabled_daemons" / job)
