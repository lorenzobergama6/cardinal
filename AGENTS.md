# Working on Cardinal

Start with the [development philosophy](CONTRIBUTING.md#development-philosophy). Keep changes small enough to review independently.

- Check the current `main` branch and preserve unrelated work. Use `fix/`, `refactor/` or `feature/` branches. Open a pull request and leave merging to the maintainer.
- Keep shared database behavior in `src/core`. Keep presentation and transport details in `src/gui` and `src/cli`.
- Preserve the [agent protocol](AGENT_PROTOCOL.md) and existing command behavior unless a change is explicitly intended.
- Follow the [local test instructions](CONTRIBUTING.md#local-development). Report the builds and drivers you tested, any skipped checks and any change in behavior.
