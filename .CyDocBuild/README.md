# CyAudioLab documentation workspace

The English and French Markdown sources live under `manual/`. Keep their page IDs and explicit anchors in sync. Increment `revision` on an English change and update the French `sourceRevision` after translation.

From the repository root with Node.js 22 or later:

```sh
npm ci --prefix .CyDocBuild
npm run build --prefix .CyDocBuild
npm run check --prefix .CyDocBuild
```

The last command validates and regenerates the offline reader. Commit the entire generated `Documentation/` folder with its matching sources. Open `Documentation/Documentation.html` from a local checkout or desktop installation. Keep `DocData/` next to it and edit the source Markdown to make changes.

The pinned MIT CyDoc package is the 0.1.0 distribution built from revision `e038c474577e1f305df3eba421f2b9c03b0f1d8d`. The archive and its notice come from the documented CyUI integration. [CyDoc source and license](https://github.com/MrMybal/CyDoc/tree/e038c474577e1f305df3eba421f2b9c03b0f1d8d)
