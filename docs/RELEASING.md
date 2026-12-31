# Making a release

## Nightly (automatic)

At midnight Quebec time, the newest successful `dev` build is published as a pre-release, if it is not published yet. The 10 newest are kept. You do nothing. To publish one now, run **Nightly** in the Actions tab.

## Full release (yours)

1. Check that `LUX_VERSION_SERIES` in `Core/Source/Lux/Core/Version.h` is the version you want.
2. In the Actions tab, open **Full release**, press **Run workflow**, keep the branch on `dev` and type the version, such as `2026.1`.
3. GitHub builds Windows on its own machines and creates a **draft** on the Releases page. The Linux zip is added when the `dev` build finishes.
4. Read the draft, edit the notes and press **Publish release**. Nothing is public before that.

To redo a draft, delete it on the Releases page, then run the workflow again. Leave the version empty to test the build without creating a draft.
