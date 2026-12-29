# DMIS31 firmware ownership

This independent fork targets dmis31/esp32s31/hpcore only. Make changes on staging.
Keep the board, runtime, provisioner, OTA and assets local to this repository.
Use the pinned manifest, SDK and scripts/build_target.sh --firmware ID.
Never import editable sources from sibling boards. Keep signed boot, compatibility
checks, recovery and rollback mandatory on the OTA path. Lab images must never
enter that path. Require explicit authorization for upload, flash or deployment.

Keep private records and keys outside Git. Inspect local and remote staging
before publication. Do not commit, push or change branches without operator
authorization. Never force-push. Publishing code does not authorize a flash.
