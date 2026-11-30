# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# The single place the product's name, identity and version are defined.
# Renaming the product or bumping PRODUCT_VERSION = editing this file (plus
# the repository directory for a rename), then regenerating what records them:
# tools/gen/update-generated.sh (skill/generated),
# SUPPLE_UPDATE_BUS_GOLDENS=1 on command-bus.tests (libs/command-bus/tests/golden),
# and tests/integration/mcp_demo.py --write (docs/demos/mcp-synth-session.md).
# Code gets these values from the generated header <supple/product.h>
# (supple::product::kName, kSlug, kVendor, kVendorId, kVersion).
set(PRODUCT_NAME "Steppe")               # display name
set(PRODUCT_SLUG "steppe")               # lowercase: binary prefix, dirs, socket names
set(PRODUCT_VENDOR "Supple Audio")
set(PRODUCT_VENDOR_ID "com.suppleaudio") # reverse-DNS prefix for plugin/extension IDs
set(PRODUCT_VERSION "0.7.0")
