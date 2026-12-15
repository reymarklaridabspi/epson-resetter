# Repository instructions

- After completing authorized changes and the relevant checks, commit and push them to `origin/main` automatically. Do not force push or overwrite other contributors' work.
- Never include logs, printer backups, service history, runtime data, credentials, or temporary build/test files in commits or release packages. Check the staged file list before every commit.
- Preserve the public visibility requested by the owner. Never embed a GitHub access token in application code, binaries, workflows, or release assets.
- For an application release, increment `VERSION` in `Source/native/erp.c`, rebuild the executable and embedded assets, update `SHA256SUMS.txt`, and run the appropriate checks. The release workflow publishes a new version after its checks pass.
