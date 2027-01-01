#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2027 Markus Sunela
# Builds for a desktop Linux host into build-host/: ./build-host.sh [make options].
set -eu
cd "$(dirname "$0")"
python3 tools/dependencies.py
make -j"$(nproc)" "$@" HOST_BUILD=1 TARGET=build-host/sample-base OBJDIR=build-host/obj
