# DMIS31 builder

Use `bash scripts/build_target.sh --firmware ID` from the firmware checkout.
`firmware_catalog.py` validates the profile, application, output, selector
and channel before `dmis31.sh` invokes west. The catalog rejects S3 IDs and
conflicting selectors. MCUboot builds need a private external key and a
separate output directory per profile. The previous S3 builder is disabled.
See [the profile matrix](../../docs/DMIS31.md).
