# esp32s3-ota-lab

A staged Over-The-Air (OTA) firmware testbed for the ESP32-S3 before industrial or production deployment.

## Concept

This project tests how an ESP32-S3 performs wireless firmware updates step by step before moving to isolated I/O, enclosures, or larger deployments. The onboard addressable RGB LED shows the current firmware state:

- Red blink: Baseline firmware running and ready for OTA update.
- Green blink: New OTA firmware flashed and running.

## Testing Stages

1. Stage 1 - Wi-Fi OTA (Red to Green Blink): Flash baseline firmware over USB, connect to Wi-Fi, blink red, and push a new binary over the air to switch to green blink.
2. Stage 2 - Signed Firmware Verification (Coming Soon): Verify signatures on firmware binaries so unsigned or modified files are rejected.
3. Stage 3 - Fail-Proof Rollback and Health Checks (Coming Soon): Use dual OTA slots and boot checks so a faulty firmware build automatically rolls back to the previous working slot.

More tests are coming soon, including dropped connections during upload, power loss recovery, version checks, and automated build/flash steps.

## Wi-Fi Credentials and Public Repo Safety

This repository is public. Do not commit real Wi-Fi SSIDs, passwords, API keys, or private signing keys.

- Put local credentials in `include/secrets.h` or `.env`.
- Add `include/secrets.h`, `secrets.h`, `.env`, key files, and build outputs to `.gitignore`.
- Commit only a template file such as `include/secrets.example.h` with placeholder values.
- Check `git status` and commit history before pushing to GitHub.

## Repository Structure

```text
esp32s3-ota-lab/
├── README.md
├── .gitignore
├── docs/
│   └── diagrams/
├── include/
│   └── secrets.example.h
│   └── secrets.h
├── fw-v1-red-ota/
├── fw-v2-green-ota/
├── signed-ota/
└── failproof-rollback/
