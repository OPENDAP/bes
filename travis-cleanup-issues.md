The YAML parses fine (checked with Ruby), and every script, properties file and `libdap4-snapshot` it references exists. I found one problem that will break the build, a few that could, and some cleanup items.

## Will break the build

**1. `PKG_CONFIG_PATH` points at the wrong directory, and that kills the "check" job** ([.travis.yml:154-156](.travis.yml#L154-L156), [172-174](.travis.yml#L172-L174))
- `prefix=$HOME/install`, and both tarballs are unpacked with `tar -C $HOME`. So libdap's `.pc` files end up in `$HOME/install/lib/pkgconfig`, which is `/home/travis/install/...`.
- `$TRAVIS_BUILD_DIR/install` is `/home/travis/build/OPENDAP/bes/install`, and as far as I can tell nothing creates it.
- In the check job, `ls -l $TRAVIS_BUILD_DIR/install/lib/pkgconfig` runs under `set -e`. When `ls` fails, the job aborts before `autoreconf`. In distcheck, the `ls` step fails and marks the job failed, but the job keeps going.
- Fix: use `$prefix/lib/pkgconfig` in both places. You could also add `$prefix/deps/lib/pkgconfig`. Line 152 hard-codes `/home/travis/install/deps/lib`, so `$prefix/deps/lib` would be more consistent there too.

## Could break the build

**2. `pip install --user awscli` on noble** ([line 87](.travis.yml#L87)). Ubuntu 24.04's system Python refuses `pip install` (PEP 668, "externally-managed-environment"). This only works if Travis's pyenv Python comes first on `PATH`. If `install` fails with `aws: command not found` or a pip error, use `pipx install awscli` or the AWS CLI v2 installer instead.

**3. `set -e` stays on in the check job** ([line 149](.travis.yml#L149)). It lasts for the rest of Travis's shell session. It's mostly harmless here because it's the last script step, but if `mk_local.sh check` fails, `besctl stop` never runs, and Travis's own after-script hooks can end abruptly. A safer form is `set -e` followed by `set +e` at the end, or wrapping the block in a subshell `( ... )`.

## Cleanup items

4. **Wrong grouping in the deploy regex** ([line 278](.travis.yml#L278)). `^rocky8|rocky9|srcdist$` reads as `^rocky8`, *or* `rocky9` anywhere, *or* `srcdist$`. You meant `^(rocky8|rocky9|srcdist)$`. Also, no job sets `rocky8` or `rocky9` any more, so it could just be `^srcdist$`.
5. **`LIBDAP_RPM_VERSION=3.22.1-0`** ([line 68](.travis.yml#L68)) is always overwritten by [line 109](.travis.yml#L109), which currently yields `3.22.1-10`. The comment "Change this when libdap version numbers change" is misleading.
6. **`gem install bundler`** ([line 86](.travis.yml#L86)) doesn't appear to be used anywhere.
7. **Make parallelism doesn't match:** `make -j16` in the check job versus `make dist -j7` and `TESTSUITEFLAGS=-j7`. It's not a bug, just worth tuning to the 2x-large VM in one place.
8. **Comments:**
   - [Line 13](.travis.yml#L13): "focal is the default" may be out of date.
   - [Line 126](.travis.yml#L126): refers to "line 25", but the branch filter is lines 22-26.
   - [Lines 88-89](.travis.yml#L88-L89): mention Java 17, but you install 21.
9. **The `never` stage** ([line 138](.travis.yml#L138)) has no jobs. That's harmless, but it's dead config.
10. **Trailing whitespace** on [line 160](.travis.yml#L160) after `make install`.
11. **The `build-docker` stage has no `if:`**, so it runs on PRs too. The Docker Hub push is still skipped on PRs because Travis doesn't deploy PRs. If PRs shouldn't spend time on the image build, add a condition.

Things I checked that are fine:
- `CMAC_ID="${AWS_ACCESS_KEY_ID}"` works because the secure vars are exported earlier in the same list.
- The `docker run ... -c 'cat bes_VERSION'` call works because the Dockerfile's entrypoint is `/bin/bash`.

Want me to fix #1, and any of the others?