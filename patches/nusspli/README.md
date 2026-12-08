# Maintained NUSspli patches

Apply the numbered `000*.patch` files in order to the pinned NUSspli
submodule revision documented in the repository's engine extraction notes.

Only patches that pass the `.github/workflows/nusspli-patches.yml` apply-check
belong in this series. Experimental downloader host-adapter work stays in
design notes until it applies cleanly and passes CI.

The patches preserve upstream licensing notices and require a real ticket;
they do not generate synthetic tickets or bypass entitlement checks.
