# Flow documentation

[Published site](https://moeryomenko.github.io/flow/) · [Quickstart](content/docs/get-started/quickstart.md) · [Examples](content/docs/guides/_index.md) · [API](content/docs/api/_index.md) · [Migration](content/docs/compatibility/migration.md) · [Testing](content/docs/development/testing.md)

Edit the English user guide under `content/`. The detailed contracts in
[api/](api/) and [memory/](memory/) remain available through source links.
Only `public/` is published. Markdown outside the Zola content tree,
including research notes and the lab inventory, stays in Git.

## Reference

| Topic | Local guide | Pages |
| --- | --- | --- |
| Execution | [Operations](content/docs/api/execution.md) | [Execution](https://moeryomenko.github.io/flow/docs/api/execution/) |
| Runtime and I/O | [Providers and shutdown](content/docs/api/runtime.md) | [Runtime and I/O](https://moeryomenko.github.io/flow/docs/api/runtime/) |
| Memory | [Storage and ownership](content/docs/api/memory.md) | [Memory](https://moeryomenko.github.io/flow/docs/api/memory/) |
| Compatibility | [Coverage and deviations](content/docs/compatibility/coverage.md) | [Coverage](https://moeryomenko.github.io/flow/docs/compatibility/coverage/) |

## Build and preview

From the repository root, use Bash, Python 3.11+, curl, GNU tar,
coreutils and diffutils. The CMake build does not use any of these site tools.

```sh
tools/docs/check sources
tools/docs/check
tools/docs/check serve
```

The first command compares the README and code blocks against their sources
without downloading anything. The second runs Zola's internal link check and
production build, then checks rendered links, assets, search and anchors.
The last command starts the local server. Follow the URL printed by Zola.
Set `BASE_URL` to override the production base for a check, including the
project path, e.g. `BASE_URL=https://example.org/flow/ tools/docs/check`.

- [Zola 0.23.6](https://github.com/getzola/zola/releases/tag/v0.23.6) (MIT)
  comes from `PATH` or `ZOLA`. On Linux x86-64 the script can fetch the GNU
  archive, verify its SHA-256 and cache it in `docs/.cache/`. On another host
  install that release locally and set `ZOLA` to its executable.
- [DevLab](https://codeberg.org/RiPetitor/devlab-theme) (MIT) is a separate
  dependency. The script fetches the [official v1.4 revision](https://codeberg.org/api/v1/repos/RiPetitor/devlab-theme/tags/v1.4)
  `6e9b53741a2e7c6a66b07146bca3203a38ee6258` and checks for version 1.4.
  The tag and commit archives matched SHA-256
  `9611dfaae1aef0f4ff407f9803da79aa0fc62f6f3388cc5ee32d1c5366b718c6`.
  For offline builds, retain both verified archives in `docs/.cache/`.
  The script compares `docs/themes/devlab-theme/` with the verified archive.
  Never edit or commit this directory. The build preserves the theme license
  and third-party notices. To update the pin, verify the upstream tag, inspect
  the diff, update the revision, SHA-256 and expected version in `tools/docs/check`
  and test from a fresh checkout. A modified theme is rejected and left intact.

To check external links separately after preparing the theme, run
`cd docs && zola check` with Zola 0.23.6 on your path.

## Add a page

Set a unique weight, a short title and a search description. Keep the section
templates `docs.html` and `doc-page.html`. Use Zola links such as
`[Run a pipeline](@/docs/get-started/quickstart.md)`, not host-root paths.
See the [guide source](content/docs/guides/scheduling.md) for a DevLab
callout and a checked example. Keep the source marker on its own line.
Use a Tera raw block for literal braces if needed, as in the managed example.
Register new mirrored files in `tools/docs/verify.py`. For standalone guide
programs, keep the source in `tools/docs/` and register its target in
`tools/docs/examples`.

To compile the three standalone guide programs against the portable
[quickstart installation](content/docs/get-started/quickstart.md), use
the same toolchain as the producer.

```sh
CXX=g++ tools/docs/examples build/quickstart-prefix
```

This optional command uses CMake, Ninja and CTest in a temporary directory.
The Pages job checks source fidelity and website output. It does not compile
Flow or require native I/O. Review search results for `sync_wait`, keyboard
navigation, code copying and mobile overflow in the preview.

## Publish from GitHub Actions

1. In **Settings → Pages → Build and deployment**, set **Source** to
   **GitHub Actions**. Restrict deployments for the `github-pages` environment
   to `main`. Check the workflow file on the default branch.
2. Pull requests build and validate the site without accessing the Pages API.
   A push to `main` in `moeryomenko/flow` or a manual run targeting that
   branch publishes the same validated artifact. A failed build blocks deployment.
3. Follow the deployment URL in Actions. Check the quickstart, one nested guide,
   search and an unknown path. If Pages is disabled, enable the source first
   and then rerun the workflow. No personal token or HTML branch is needed.
4. To roll back, restore the last working content and dependency pins through
   the normal review process. Publish the resulting revision from `main`.
