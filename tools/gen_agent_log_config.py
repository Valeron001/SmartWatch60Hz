#!/usr/bin/env python3
"""Generate uni_agent_log_config.h for custom agent firmware builds."""

import argparse
import os
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--url",
        default=os.environ.get(
            "UNI_AGENT_LOG_URL",
            "https://control.otattcounter.ru/api/v1/agent-dev/logs/ingest",
        ),
    )
    parser.add_argument("--disable", action="store_true")
    parser.add_argument("--project", default=".")
    args = parser.parse_args()

    header = (
        Path(args.project)
        / "components"
        / "uni_agent_log"
        / "include"
        / "uni_agent_log_config.h"
    )
    header.parent.mkdir(parents=True, exist_ok=True)
    if args.disable:
        header.write_text(
            "#pragma once\n"
            "#define UNI_AGENT_LOG_ENABLED 0\n",
            encoding="utf-8",
        )
        print(f"disabled: {header}")
        return 0
    url = args.url.replace("\\", "\\\\").replace('"', '\\"')
    header.write_text(
        "#pragma once\n"
        "#define UNI_AGENT_LOG_ENABLED 1\n"
        f'#define UNI_AGENT_LOG_URL "{url}"\n',
        encoding="utf-8",
    )
    print(f"generated: {header}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
