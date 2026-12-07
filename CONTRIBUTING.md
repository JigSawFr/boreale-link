# Contributing

Thanks for helping. boreale-link is a small C library shared by the Boréale
homebrews: nothing in it allocates, and nothing in it knows a particular
homebrew.

## Build and test

```sh
make test                  # every host suite, with ASan/UBSan, -Werror
CC=clang make test         # the same with clang
make build/tests/<suite> && build/tests/<suite>   # one suite
```

A new module adds its sources to the suite's list in the `Makefile`. CI also
builds every source for the Switch (devkitPro) and runs the host agent smoke
test; that build only exists in CI.

## Rules

- No allocation and no thread of your own; every `.c` compiles for the Switch
  (aarch64, `-Werror`) and for the host.
- A file shared between versions carries an integer `schema`: adding a key keeps
  it, a key that changes meaning raises it. A reader skips what it does not know
  and treats a newer `schema` as absent, without rewriting it. Each reader has
  tests for absent, newer and unknown key.
- A change to an interface says which homebrews must follow.

## Pull requests

- Branch from `main` (`feat/…`, `fix/…`, `docs/…`), commits and PR title in
  [Conventional Commits](https://www.conventionalcommits.org/) with a scope
  (`fix(json): …`): CI checks the title.
- Fill in the PR template. Squash merge.
