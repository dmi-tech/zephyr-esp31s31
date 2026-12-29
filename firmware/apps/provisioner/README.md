# ESP32-S3 factory provisioner

This temporary signed image writes Wi-Fi/DNS endpoints, tenant/executor
identity, mTLS credential and command public key to protected storage. It is
never published as an OTA artifact.

Re-running the physical workflow preserves the executor UUID and unrelated
protected state. Changed CA or device credentials are replaced as one set with
an in-memory rollback copy; a credential rotation does not require erasing the
protected-storage partition.

Factory automation invokes `scripts/build_target.sh esp32s3-provision` with
an isolated `/dev/shm` build directory and provisioning bundle. The command
requires the production MCUboot key and rejects persistent bundle paths. Flash
and completion-marker handling must remain in the controlled factory workflow.
