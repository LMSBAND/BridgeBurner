#!/bin/bash
# BridgeBurner launcher script

cd /app/lib/python3.*/site-packages/bridgeburner 2>/dev/null || cd /app/share/bridgeburner

# Start the backend server
exec python3 -m uvicorn backend.main:app --host 127.0.0.1 --port 8000
