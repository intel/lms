#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2021-2026 Intel Corporation
from conan import ConanFile
import os

class LMSConan(ConanFile):
    name = "lms"
    generators = "CMakeDeps", "CMakeToolchain"
    settings = "os", "arch", "compiler", "build_type"
    options = {"build_tests": [True, False]}
    default_options = {"build_tests": False, "libxml2/*:zlib": False, "libxml2/*:iconv": False}

    def requirements(self):
        if self.settings.os == "Windows":
            self.requires("libxml2/2.15.4@mesw/stable")
            self.requires("ace/8.0.8@mesw/stable")
        else:
            if os.environ.get("LOCAL_ACE", None):
                self.requires("ace/8.0.8@mesw/stable")
        if self.options.build_tests:
            self.requires("gtest/1.16.0@mesw/stable")
