# Reporting a security issue

Please keep sensitive reports out of public issues and pull requests. If the repository offers **Security → Report a vulnerability**, use that private form. Otherwise, ask the maintainer for a private contact channel without posting details.

Include the affected commit or release, platform, driver, observed impact and a minimal example using synthetic data. Omit credentials, connection strings, database dumps and personal information.

## Saved connections

Have your secret manager or launcher set a variable such as `CARDINAL_DB_REPORTS` to the **complete ODBC connection string**. Pass the literal reference to Cardinal. Both programs need the variable in their environment when connecting.

```sh
cardinal-cli connections add reports -s env:CARDINAL_DB_REPORTS
cardinal-cli test -c reports
cardinal -c reports
```

In the desktop app, enter `env:CARDINAL_DB_REPORTS` as the entire connection string before saving. Names must start with `CARDINAL_DB_` followed by uppercase ASCII letters, digits or underscores. Cardinal saves the reference and resolves it only when connecting. Keep secrets out of command arguments, shell history, profile names and driver paths. Environment variables can be inherited by child processes.

**Existing profiles stay readable.** To migrate, replace each saved string using the same name and the command above. Check old profiles and backups separately. Save rejects common password, token and secret attributes, but driver-specific fields can escape detection. All literal fields are plaintext. Use a user-only directory outside the checkout for `CARDINAL_HOME`.

## SQL and diagnostics

The desktop normally saves SQL, errors and open tabs. Set `CARDINAL_PRIVATE_SQL=1` before launch to skip history and session reads and writes. Existing files remain. Save any work you need before closing. Explicit saves, exports, connection settings and driver logs are separate. Review diagnostics before sharing them.
