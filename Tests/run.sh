#!/bin/zsh -f
set -eu
cd "${0:A:h:h}"
mkdir -p build
xcrun swiftc -target arm64-apple-macosx13.0 Sources/{AwakePlan,MacPower,MCP}.swift Tests/main.swift -o build/check
build/check
