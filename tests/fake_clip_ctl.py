#!/usr/bin/env python3
"""Test-only client for machines without the Clip Bridge source checkout."""

import json
import os
import socket
import sys


def main():
    command, *args = sys.argv[1:]
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as connection:
        connection.connect(os.environ["MPC_EXT_SOCK"])
        with connection.makefile("rb") as response:
            def request(payload, many=False):
                connection.sendall((payload + "\n").encode())
                while True:
                    line = response.readline().decode()
                    if not line:
                        raise SystemExit("incomplete fake socket response")
                    print(line, end="")
                    if line.startswith("ERR "):
                        raise SystemExit(1)
                    if not many or line.startswith("END "):
                        return

            if command != "write-notes":
                request(" ".join((command.upper(), *args)), command in ("list", "tracks", "read"))
                return

            filename, guard = args
            with open(filename, encoding="utf-8") as file:
                data = json.load(file)
            assert data["ticks_per_step"] == 1
            length = data["clip_len_ticks"]
            (track,) = data["tracks"]
            column = track["track"] - 1
            row = track["row"]
            request("HELLO")
            request(f"SET_LEN {column} {row} {length} {guard}")
            notes = track["notes"]
            for start in range(0, max(1, len(notes)), 512):
                chunk = notes[start:start + 512]
                end = length if not start else 0
                lines = [f"REPLACE {column} {row} -1 0 {end} {len(chunk)} {guard}"]
                for note in chunk:
                    assert note["step"] + note["length_steps"] <= length
                    lines.append("{note} {step} {velocity} {length_steps} 100".format(**note))
                request("\n".join(lines))


if __name__ == "__main__":
    main()
