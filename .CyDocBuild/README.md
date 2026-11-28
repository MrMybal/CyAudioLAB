# CyAudioLab documentation workspace

The complete English and French Markdown sources live under `manual/`. Keep page IDs, explicit anchors and media/node/port IDs in sync. Increment `revision` on an English change and update the French `sourceRevision` after translation. The application version is **0.1.2**; its documentation reader is **CyDoc 0.2.0**.

From the repository root with Node.js 22 or later:

```sh
npm ci --prefix .CyDocBuild
npm run build --prefix .CyDocBuild
npm run check --prefix .CyDocBuild
```

Both `build` and `check` validate and regenerate the offline reader. Their post-scripts apply the application-owned `reader.html` entry template (with the official classic-script bootstrap), and copy license and dependency notices into `Documentation/DocData/`. Commit the entire generated `Documentation/` folder with its matching sources, package archive and lockfile. Open `Documentation/Documentation.html` directly from a local checkout or desktop installation. Keep `DocData/` next to it and edit the source Markdown to make changes. The Desktop installation already copies the complete folder.

The pinned MIT CyDoc package is the **0.2.0** distribution built from main commit [`9837f815cdaa67e3206f68e15d04f4700f040dbf`](https://github.com/MrMybal/CyDoc/tree/9837f815cdaa67e3206f68e15d04f4700f040dbf). CyDoc is not distributed through the public npm registry: use `vendor/cydoc-0.2.0.tgz` and the committed lockfile.

## Authoring and navigation

- Keep the five original page IDs and anchors. `quickstart` is a child of `overview`; `tools` and `evidence` are children of `analysis`. Troubleshooting and plugin reference are directly reachable. `parent` controls the tree; `previous` / `next` define the learning path independently of it.
- Illustrated pages explicitly retain `kind: guide`, so search can find their explanations as guides. Only the used `image` and `graph` readers are enabled. Static diagrams need no extra module; Three.js is not required.
- The English entry is `#/en/overview`, the French entry `#/fr/overview`; tutorial links use `#/en/quickstart` or `#/fr/quickstart`. F1 and the application's help menu retain their overview destinations. Host file URLs must encode spaces and non-ASCII characters correctly.
- Author links as `doc:page#anchor` and assets as `assets/...`. Do not prepend `DocData/`. No application logo is currently supplied, so the default book icon is retained.
- Keep AI guidance in generated `Documentation/DocAI.md`, outside the human tree and search. Build procedures and private working records belong here or in ignored `internal/`, outside `manual/`. Never repair generated bundles or manifests by hand.

## Refresh the pinned reader

Read the installed guides in `node_modules/cydoc/ai/`: [index](node_modules/cydoc/ai/README.md), [updates](node_modules/cydoc/ai/UPDATE.md), [integration](node_modules/cydoc/ai/INTEGRATION.md) and [authoring](node_modules/cydoc/ai/AUTHORING.md). They also exist in the [pinned source tree](https://github.com/MrMybal/CyDoc/tree/9837f815cdaa67e3206f68e15d04f4700f040dbf/ai).

To reproduce the archive, prepare an isolated checkout under `.CyDocBuild/internal/CyDoc`, select the exact commit above, run `npm ci`, then `npm pack --pack-destination ../../vendor`. Packing runs the upstream build. Copy its `LICENSE` to `vendor/CyDoc-LICENSE.txt`. If the version changed, update the local archive dependency, then run `npm install --prefix .CyDocBuild` from the application root to refresh the lockfile and rebuild. This local procedure requires neither publication nor GitHub Actions.

Verify both editions, the tree and breadcrumbs, Previous/Next, existing deep links, search, image enlargement, diagram text/enlargement and graph text/exploration using the exported `file://` reader. Check compact layouts as well. Keep verification reports outside the human manual.
