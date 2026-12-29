# OTA application domain

The OTA domain is private to this ESP32-S3 repository. It is split by runtime
responsibility so product applications do not own network or security policy:

- `core/`: artifact contract, durable state, rollback and watchdog policy.
- `dns/`: hostname resolution adapter.
- `tls/`: mutually authenticated TLS implementation and key handle use.
- `transport/`: HTTPS/WebSocket framing and artifact transfer.
- `provisioning/`: validated identity/configuration loading API.
- `integration/`: board-owned OTA status and hardware adaptation.

The executable applications are siblings at `apps/device_runtime/` and
`apps/provisioner/`. Dependencies flow from executables to modules. Modules never import a product
application, another board repository, or generated build output.
