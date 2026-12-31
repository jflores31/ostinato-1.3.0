# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs a scenario through a Controller. Its URL and the key come from
OSTINATO_URL and OSTINATO_KEY: never from the command line, which other
programs see. Exits with 0 only if the job completed."""

import argparse
import json
import os
import sys

from ostinato_next import Client, NotFoundError, OstinatoError


def main():
    parser = argparse.ArgumentParser(description="Runs a scenario.")
    parser.add_argument("scenario", help="scenario file (JSON)")
    parser.add_argument("--report", help="write the report of the job here")
    arguments = parser.parse_args()
    client = Client(os.environ["OSTINATO_URL"], os.environ["OSTINATO_KEY"])
    with open(arguments.scenario, "rb") as file:
        document = file.read()

    for warning in client.validate(document):
        print("warning:", warning)
    job_id = client.create_job(document)["id"]
    print("job", job_id, flush=True)
    job = None
    try:
        client.start(job_id)
        while job is None:
            try:
                job = client.wait(job_id, timeout=1, poll=0.5)
            except TimeoutError:
                counters = client.stats(job_id)["ports"]
                if counters:
                    print(json.dumps(counters), flush=True)
    finally:
        # Ctrl+C, or an error: the job may be sending, also if start() failed
        if job is None:
            try:
                client.stop(job_id)
            except OstinatoError as error:
                print(f"job {job_id} may still be running, stop failed: "
                      f"{error}", file=sys.stderr)

    for warning in job["warnings"]:
        print("warning:", warning)
    print("state:", job["state"])
    if job.get("error"):
        print("error:", job["error"])
    if arguments.report:
        try:
            report = client.report(job_id)
        except NotFoundError:
            print("the job has no report")
        else:
            with open(arguments.report, "w", encoding="utf-8") as file:
                json.dump(report, file, indent=2)
    return 0 if job["state"] == "completed" else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
    except OstinatoError as error:
        print("error:", error, *error.issues, sep="\n", file=sys.stderr)
        sys.exit(2)
