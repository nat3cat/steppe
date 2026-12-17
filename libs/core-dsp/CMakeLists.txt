# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
supple_add_library(core-dsp SOURCES src/dsp.cpp src/oversampler.cpp DEPS supple::core-base PRIVATE_DEPS supple::pocketfft)
supple_hot_sources(src/dsp.cpp src/oversampler.cpp)
supple_add_tests(core-dsp SOURCES tests/test_dsp.cpp tests/test_kernels.cpp tests/test_oversampler.cpp LABELS rt)
