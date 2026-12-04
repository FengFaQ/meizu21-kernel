# Archive link layout

Two of the 18 external archives carry pure symlink layouts:

* `layout.tar.gz` - maps `dataipa` to the extracted `src-cand-7239069` tree.
* `overlay.tar.gz` - provides `overlay/inc/net/*.h` forwarding headers into
  the separate `wlan-platform` archive.

They are not extracted because the export target may be exFAT, which
cannot store symbolic links.  Instead:

* `layout.md` / `overlay.md` describe every link,
* `symlinks.tsv` is a machine-readable list (also includes the symlinks
  found inside the real source archives),
* `recreate-pure-links.sh` recreates the pure-archive links with `ln -s`
  on a POSIX filesystem.

Symlinks inside the real archives are materialised portably: regular-
file targets are dereferenced into a copy, directory targets become a
directory containing `SYMLINK.txt`, and self-links (`.wcn6450 -> .`
and friends) are skipped.  Use the TSV to restore exact links on POSIX.
