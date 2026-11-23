---
id: evidence
title: Save and replay a case
description: Keep annotations, original hashes and the replay audit.
section: Investigation
order: 20
revision: 3
---

## Record your observations {#annotations}

On the **Signal** page, select a passage or place the cursor, open the **Annotate** tab and choose **New annotation**. Give it a label and a note. Select the relevant channel or channel combination and a frequency band when useful. Annotations appear as marks above the waveform and in the navigator.

The **Annotations** page lists the annotations of every file in the case. Select one to edit or delete it; double-click it to display the passage. Analysis records keep the analyzer versions, selected frames, settings and measured values.

## Save the manifest and its assets {#save}

Choose **Save case** (**Ctrl+S**) to write a JSON manifest. Keep the audio originals at their recorded locations. The case uses paths and SHA-256 hashes to find and check these sources. Keep the `cyaudiolab-assets/` folder beside the manifest to preserve the derived excerpts and any copied C2PA sidecars. The command bar and the status bar show when the case has unsaved changes.

## Verify and export {#replay}

Open the **Integrity** page and choose **Verify the case**, or press **F5**. The verification checks the sources and derived files and reruns the recorded measurements. The page shows how many files were verified and how many analyses were reproduced, the expected and observed SHA-256 hashes and the status of each analysis. The **Results** page also shows the status of each result.

A difference gives the recorded value, the recalculated value and the effective tolerance. The report distinguishes a measurement mismatch from a blocked or unavailable analysis. If you cancel, the active verification stops at its next checkpoint.

Use **Export HTML report** for a readable dossier and **Export replay JSON** to keep a machine-readable replay audit. Keep the JSON manifest for reopening the case.

The report opens with the case details and your conclusions. Under **Report contents** on the Integrity page, choose whether it includes the annotations and the analysis history; choose the results with **Include in the report** on the Results page. Omitted results remain in the case and in the verification, and the report states how many were left out.
