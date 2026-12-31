# SPDX-License-Identifier: GPL-3.0-or-later
"""The drones and ports of a Controller. Its URL and the key come from
OSTINATO_URL and OSTINATO_KEY: never from the command line, which other
programs see."""

import os
import sys

from ostinato_next import Client, OstinatoError


def main():
    client = Client(os.environ["OSTINATO_URL"], os.environ["OSTINATO_KEY"])
    for agent in client.agents():
        print(agent["id"], agent["address"], agent["state"])
        for port in client.ports(agent["id"]):
            print(f"  {port['id']}  {port['name']}  link {port['link']}  "
                  f"{port['speed_mbps']} Mbps")


if __name__ == "__main__":
    try:
        main()
    except OstinatoError as error:
        sys.exit(f"error: {error}")
