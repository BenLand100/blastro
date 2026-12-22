# Gentoo Ebuild Overlay Example for BLastro

This directory provides ready-to-use **EAPI 8** Gentoo ebuilds for BLastro:

- `sci-astronomy/blastro/blastro-0.6.2.ebuild` — tagged release build (`v0.6.2`)
- `sci-astronomy/blastro/blastro-9999.ebuild` — live `git-r3` build tracking `master`
- `sci-astronomy/blastro/metadata.xml` — package & `USE` flag metadata

## Installing via a Local Overlay

1. Create a local Portage repository (if you do not already have one):

   ```bash
   sudo mkdir -p /var/db/repos/local/{metadata,profiles}
   echo "local" | sudo tee /var/db/repos/local/profiles/repo_name
   printf "masters = gentoo\nauto-sync = false\n" | sudo tee /var/db/repos/local/metadata/layout.conf

   sudo tee /etc/portage/repos.conf/local.conf <<'EOF'
   [local]
   location = /var/db/repos/local
   auto-sync = no
   EOF
   ```

2. Copy the `sci-astronomy/blastro` package directory into your local overlay:

   ```bash
   sudo mkdir -p /var/db/repos/local/sci-astronomy
   sudo cp -r packaging/gentoo/sci-astronomy/blastro /var/db/repos/local/sci-astronomy/
   ```

3. Generate the `Manifest` (fetches the release tarball for `0.6.2` and computes checksums):

   ```bash
   sudo ebuild /var/db/repos/local/sci-astronomy/blastro/blastro-0.6.2.ebuild manifest
   ```

   *(If you only want the live `9999` ebuild, run `ebuild ...blastro-9999.ebuild manifest` instead.)*

4. Unmask `~amd64` (or `**` for `9999`) and emerge:

   ```bash
   # For the 0.6.2 release:
   echo "sci-astronomy/blastro ~amd64" | sudo tee /etc/portage/package.accept_keywords/blastro
   sudo emerge -av sci-astronomy/blastro

   # Or for the live git ebuild:
   echo "=sci-astronomy/blastro-9999 **" | sudo tee /etc/portage/package.accept_keywords/blastro
   sudo emerge -av =sci-astronomy/blastro-9999
   ```

## USE Flags

| Flag | Default | Description |
| :--- | :--- | :--- |
| `tiff` | enabled (`+tiff`) | Native 8/16/32-bit float TIFF support (`media-libs/tiff`) |
| `lz4` | enabled (`+lz4`) | LZ4-compressed XISF support (`app-arch/lz4`) |
| `zstd` | enabled (`+zstd`) | Zstd-compressed XISF support (`app-arch/zstd`) |
| `test` | disabled | Build and run the CTest suite (`QT_QPA_PLATFORM=offscreen`) |
