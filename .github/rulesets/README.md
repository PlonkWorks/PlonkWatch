# Branch protection

`aaron-approves.json` is the ruleset that makes every change to `main` and `develop` go through
Aaron. It is the same ruleset PlonkFlash has. GitHub does not read this file: it is kept here so
the protection can be re-created, and so it is reviewed like any other change.

What it does, together with `.github/CODEOWNERS` (which makes Aaron the owner of every file):

- nobody can push to `main` or `develop` directly: every change is a pull request;
- a pull request needs an approval from a code owner, so only Aaron's approval unlocks it;
- a new push to a pull request throws away an earlier approval;
- the two branches can't be deleted or force-pushed.

The one exception is the organisation's admins (Aaron), who may merge a pull request without
another approval. GitHub does not let anyone approve their own pull request, so without this
Aaron could not merge his own work. It applies to pull requests only: a direct push is still refused.

**To apply it** (needs admin on the repo, so as Aaron):

```bash
GH_TOKEN=$(gh auth token -u plonklab) gh api -X POST repos/PlonkWorks/PlonkWatch/rulesets \
    --input .github/rulesets/aaron-approves.json
```

**To check it:** `gh api repos/PlonkWorks/PlonkWatch/rulesets --jq '.[].name'`, then try to push
to `develop` from a clone: it must be refused.
