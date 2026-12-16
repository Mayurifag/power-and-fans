# Actionlint runner label

Actionlint 1.7.12 does not recognize GitHub's hosted `xcode-27` runner.
`.github/actionlint.yml` registers that label for linting only.
Remove the file when `actionlint` accepts the workflow without it.
