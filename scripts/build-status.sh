#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
O=build/guest-status
mkdir -p "$O"
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=16.0 -O1 -Wall -fobjc-arc \
  -framework Foundation guest/status/idroid-statusd.m -o "$O/idroid-statusd"
codesign -f -s - --entitlements guest/status/idroid-statusd.entitlements "$O/idroid-statusd"
