---
id: evidence
title: Save and replay a case
description: Keep annotations, original hashes and the replay audit.
section: Investigation
order: 20
parent: analysis
previous: tools
next: troubleshooting
kind: guide
revision: 4
---

## Record your observations {#annotations}

On the **Signal** page, select a passage or place the cursor, open the **Annotate** tab and choose **New annotation**. Give it a label and a note. Select the relevant channel or channel combination and a frequency band when useful. Annotations appear as marks above the waveform and in the navigator.

The **Annotations** page lists the annotations of every file in the case. Select one to edit or delete it; double-click it to display the passage. Analysis records keep the analyzer versions, selected frames, settings and measured values.

## Save the manifest and its assets {#save}

Choose **Save case** (**Ctrl+S**) to write a JSON manifest. Keep the audio originals at their recorded locations. The case uses paths and SHA-256 hashes to find and check these sources. Keep the `cyaudiolab-assets/` folder beside the manifest to preserve the derived excerpts and any copied C2PA sidecars. The command bar and the status bar show when the case has unsaved changes.

### Files to keep together {#case-files}

| Item | Purpose | Needed to reopen or replay? |
| --- | --- | --- |
| Case JSON manifest | Sources, annotations, settings and recorded results | Yes |
| Original audio | Source bytes at their recorded paths | Yes; the manifest does not contain the audio |
| `cyaudiolab-assets/` beside the manifest | Derived excerpts and copied sidecar manifests | Yes, when the case uses them |
| Exact external plugins / pinned models | Repeat the analyses that depend on them | For those analyses |
| Exported HTML / replay JSON | Read conclusions / examine the replay audit | Does not replace the case manifest |

The diagram shows which inputs verification needs and which files are reports. It does not represent a self-contained archive: original audio paths still have to resolve.

```diagram
{"type":"flow","title":"From case files to a report","description":"Verification checks source hashes and recomputes recorded analyses from the case inputs; reports describe the outcome.","nodes":[{"id":"original","label":"Original audio","x":20,"y":20},{"id":"manifest","label":"Case JSON and derived assets","x":20,"y":160},{"id":"verify","label":"Verify hashes and measurements","x":330,"y":90},{"id":"report","label":"HTML report and replay JSON","x":640,"y":90}],"edges":[{"from":"original","to":"verify"},{"from":"manifest","to":"verify"},{"from":"verify","to":"report"}]}
```

## Verify and export {#replay}

Open the **Integrity** page and choose **Verify the case**, or press **F5**. The verification checks the sources and derived files and reruns the recorded measurements. The page shows how many files were verified and how many analyses were reproduced, the expected and observed SHA-256 hashes and the status of each analysis. The **Results** page also shows the status of each result.

A difference gives the recorded value, the recalculated value and the effective tolerance. The report distinguishes a measurement mismatch from a blocked or unavailable analysis. If you cancel, the active verification stops at its next checkpoint.

Verification establishes whether the saved measurements can be reproduced with these inputs and analyzers. It does not establish that the recording is authentic or that an interpretation is correct. For a missing source, mismatched hash or unavailable analyzer, follow [the replay checks](doc:troubleshooting#replay).

Use **Export HTML report** for a readable dossier and **Export replay JSON** to keep a machine-readable replay audit. Keep the JSON manifest for reopening the case.

The report opens with the case details and your conclusions. Under **Report contents** on the Integrity page, choose whether it includes the annotations and the analysis history; choose the results with **Include in the report** on the Results page. Omitted results remain in the case and in the verification, and the report states how many were left out.
