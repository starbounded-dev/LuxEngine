# Contributing

1. Branch from `dev` as `feature/`, `feat/`, `fix/`, `perf/` or `test/<slug>` and open the pull request
   against `dev`. CI builds only those names.
2. Build on Windows: `scripts\Setup.bat` the first time, `scripts\Win-GenProjects.bat` after adding or
   removing files. See [Building](.claude/docs/Building.md).
3. Follow [the code conventions](.claude/docs/Conventions.md). The other guides are listed in
   [CLAUDE.md](CLAUDE.md), which also holds the working rules for coding agents.
4. Fill in the [pull request checklist](.github/pull_request_template.md). "PR checklist" and
   "CI result" must pass before a merge.

Bugs and ideas go to [GitHub Issues](https://github.com/starbounded-dev/LuxEngine/issues). Please also
read the [code of conduct](CODE_OF_CONDUCT.md).
