#!/usr/bin/env python3
"""Exercise native PulseAudio module identity in fresh, private user daemons."""
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

NAME = "MagicPodsVirtualMic_00_01_02_03_04_05"


def exercise(driver, runtime):
    env = {**os.environ, "LC_ALL": "C", "XDG_CONFIG_HOME": str(runtime / "config"), "XDG_RUNTIME_DIR": str(runtime),
           "PULSE_COOKIE": str(runtime / "cookie"),
           "PULSE_RUNTIME_PATH": str(runtime / "pulse"), "PULSE_SERVER": "unix:" + str(runtime / "native")}
    daemon = helper = None

    def pactl(*args):
        return subprocess.check_output(["pactl", *map(str, args)], env=env, text=True, timeout=5).strip()

    def start_server():
        nonlocal daemon
        daemon = subprocess.Popen(["pulseaudio", "-n", "--daemonize=no", "--exit-idle-time=-1",
            "--load=module-native-protocol-unix socket=" + str(runtime / "native") + " auth-anonymous=true"],
            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            ping = subprocess.run(["pactl", "info"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            if ping.returncode == 0:
                return
            if daemon.poll() is not None:
                break
            time.sleep(0.025)
        raise RuntimeError("Private PulseAudio server did not start")

    def start_helper():
        nonlocal helper
        helper = subprocess.Popen([driver], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env)

    def request(command):
        helper.stdin.write(command + "\n")
        helper.stdin.flush()
        while True:
            line = helper.stdout.readline()
            if line.startswith("RESULT "):
                return line[7:].strip()
            if not line:
                raise RuntimeError("Core helper exited during " + command)

    def native_modules():
        return {int(line.split("\t")[0]): line.split("\t")[2]
                for line in pactl("list", "short", "modules").splitlines() if "\tmodule-pipe-source\t" in line}

    def owned_module():
        return next((i, args) for i, args in native_modules().items() if "source_name=" + NAME + " " in args)

    def source_index():
        return next(line.split("\t")[0] for line in pactl("list", "short", "sources").splitlines()
                    if line.split("\t")[1] == NAME)

    def new_session():
        token = request("create")
        assert re.fullmatch("[a-fA-F0-9-]{36}", token), token
        assert request("open") == "yes"
        return token

    def timed_out(*_):
        raise TimeoutError("Native PulseAudio regression timed out")

    previous_handler = signal.signal(signal.SIGALRM, timed_out)
    signal.alarm(50)
    try:
        start_server()
        # A different source using the old predictable filename must survive.
        legacy_fifo = runtime / (NAME + ".fifo")
        legacy = int(pactl("load-module", "module-pipe-source", "source_name=Unrelated",
                           "file=" + str(legacy_fifo)))
        start_helper()
        token = new_session()
        index, _ = owned_module()
        original_fifo = runtime / NAME / (token + ".fifo")
        assert not original_fifo.exists() and legacy in native_modules() and legacy_fifo.is_fifo()

        # A clean process crash leaves an identifiable orphan; a new Core may
        # reclaim exactly that source once the previous directory lock is free.
        helper.kill()
        helper.wait(timeout=5)
        start_helper()
        new_token = new_session()
        assert new_token != token and index not in native_modules() and legacy in native_modules()
        # Replay the post-load / pre-writer state using the actual inode receipt.
        # A different FIFO at that name cannot be removed by a recovering Core.
        fifo = runtime / NAME / (new_token + ".fifo")
        receipt, = fifo.parent.glob(fifo.name + ".*.owner")
        helper.kill()
        helper.wait(timeout=5)
        os.mkfifo(fifo)
        foreign_inode = fifo.stat().st_ino
        start_helper()
        assert request("create") == "closed"
        assert fifo.stat().st_ino == foreign_inode and receipt.stat().st_ino != foreign_inode
        fifo.unlink()
        os.link(receipt, fifo)
        token = new_session()
        assert token != new_token and not fifo.exists() and not receipt.exists()
        index, _ = owned_module()
        original_fifo = runtime / NAME / (token + ".fifo")
        daemon.terminate()
        daemon.wait(timeout=5)
        start_server()

        # Reuse the exact numeric module ID and source name on a different
        # server. Use the old FIFO pathname too: the old object owns neither.
        for _ in range(1, index):
            pactl("load-module", "module-null-sink")
        replacement = int(pactl("load-module", "module-pipe-source", "source_name=" + NAME,
                                "file=" + str(original_fifo), "source_properties=deck.mic.session=replacement"))
        assert replacement == index
        assert request("open") == "no"
        assert request(f"mute {source_index()}") == "no"
        assert request("drop") == "ok"
        assert replacement in native_modules() and original_fifo.is_fifo()
        # A competing source also survives a fresh attempt to publish.
        assert request("create") == "closed"
        assert replacement in native_modules() and original_fifo.is_fifo()
        pactl("unload-module", replacement)

        token = new_session()
        index, _ = owned_module()
        # A replacement may even repeat every visible tag and numeric index.
        # The previous daemon receipt must not authorize mixer writes or cleanup.
        old_index = source_index()
        assert request("read-mute") == "live"
        assert request(f"mute {old_index}") == "yes" and request("read-mute") == "muted"
        original_fifo = runtime / NAME / (token + ".fifo")
        daemon.terminate()
        daemon.wait(timeout=5)
        start_server()
        for _ in range(1, index):
            pactl("load-module", "module-null-sink")
        clone = int(pactl("load-module", "module-pipe-source", "source_name=" + NAME,
                          "file=" + str(original_fifo), "source_properties=deck.mic.session=" + token))
        assert clone == index and source_index() == old_index
        assert pactl("get-source-mute", NAME) == "Mute: no"
        assert request("read-mute") == "unknown" and request(f"mute {old_index}") == "no"
        assert pactl("get-source-mute", NAME) == "Mute: no"
        original_fifo.unlink()
        assert request("open") == "no" and request("drop") == "ok"
        assert request("create") == "closed" and clone in native_modules()
        pactl("unload-module", clone)
        token = new_session()
        index, _ = owned_module()
        # External module removal on the same running server invalidates IsOpen.
        pactl("unload-module", index)
        assert request("open") == "no"
        assert request("drop") == "ok"
        assert new_session() != token
        index, _ = owned_module()
        assert request("drop") == "ok" and index not in native_modules()
    finally:
        signal.alarm(0)
        signal.signal(signal.SIGALRM, previous_handler)
        if helper is not None and helper.poll() is None:
            helper.kill()
            helper.wait()
        if daemon is not None and daemon.poll() is None:
            daemon.terminate()
            daemon.wait(timeout=5)


if __name__ == "__main__":
    if os.geteuid() == 0 or not all(shutil.which(x) for x in ["pulseaudio", "pactl"]):
        print("Requires pulseaudio and pactl under an unprivileged user")
        sys.exit(77)
    with tempfile.TemporaryDirectory(prefix="magicpods-pulse-") as directory:
        exercise(os.path.abspath(sys.argv[1]), Path(directory))
    print("Native PulseAudio restart, ownership, FIFO and recovery checks passed")
