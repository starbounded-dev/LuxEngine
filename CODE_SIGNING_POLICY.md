# Code signing policy

**Releases are not signed yet.** LuxEngine plans to apply to SignPath Foundation. Once the project is accepted, signed releases will carry this notice:

> Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/)

## What gets signed

Only programs and installers that this repository's GitHub Actions workflow builds from this repository's source and build scripts. Libraries from other open source projects may be included in a package, but are not signed as LuxEngine's own.

## Team

| Role | Members |
|---|---|
| Committers and reviewers | [@sheazywi](https://github.com/sheazywi) |
| Approvers | [@sheazywi](https://github.com/sheazywi) |

## Releases

The alpha pre-releases are built and published automatically from `dev` and are not signed. Only @sheazywi can publish a full release.

A committer reviews every change from anyone else before it is merged. An approver approves each release by hand before it is signed. Every member uses multi-factor authentication on GitHub and SignPath.

## Privacy

See the [privacy policy](PRIVACY.md).
