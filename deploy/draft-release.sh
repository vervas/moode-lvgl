#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# draft-release.sh TAG — draft a GitHub release from dist/ (make dist) and the
# tag's message: its first line goes in the title, the rest is the notes.
# Run by .github/workflows/release.yml; publishing the draft is up to you.
set -euo pipefail
cd "$(dirname "$0")/.."
TAG="${1:?usage: draft-release.sh TAG}"
N="moode-lvgl-$TAG-arm64"
(cd dist && sha256sum -c "$N.tar.gz.sha256")

# From GitHub: a CI checkout may have the tag without its message
git fetch -q --force origin "refs/tags/$TAG:refs/tags/$TAG"
if [ "$(git cat-file -t "refs/tags/$TAG")" != tag ]; then
    echo "draft-release: $TAG has no message (use git tag -a)" >&2
    exit 1
fi

notes() {
    git for-each-ref --format='%(contents:body)' "refs/tags/$TAG"
    cat <<EOF
## Install or update on the player
\`$N.tar.gz\` contains the arm64 binary (built from this tag) and the install files.
\`\`\`bash
tar xzf $N.tar.gz
sudo bash $N/install.sh
sudo moode-lvgl-mode lvgl          # back to moOde's browser kiosk: sudo moode-lvgl-mode browser
\`\`\`
Or from the source: \`make deploy\` (see \`deploy/README.md\`).
EOF
}

subject=$(git for-each-ref --format='%(contents:subject)' "refs/tags/$TAG")
notes | gh release create "$TAG" --draft --verify-tag --title "$TAG — $subject" --notes-file - \
    "dist/$N.tar.gz" "dist/$N.tar.gz.sha256"
