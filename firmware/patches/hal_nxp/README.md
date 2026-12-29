# esp32s3 hal_nxp dependency patches

`0000-local-worktree-baseline.patch` preserves the dependency changes already
present in this board workspace on 2026-10-03. Bootstrap applies this baseline
before the numbered feature patches. Replaying the complete patch set from
the pinned dependency commit reproduced the existing files byte for byte.
