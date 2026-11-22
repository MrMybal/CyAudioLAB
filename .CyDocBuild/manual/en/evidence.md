---
id: evidence
title: Save and replay a case
description: Keep annotations, original hashes and the replay audit.
section: Investigation
order: 20
revision: 1
---

## Record your observations {#annotations}

In **Annotations**, create an annotation for a frame position or range. Give it a label and note. Select the relevant channel or channel combination and a frequency band when useful. Analysis records keep the analyzer versions, selected frames, settings and measured values.

## Save the manifest and its assets {#save}

Choose **Case actions → Save case** to write a JSON manifest. Keep the audio originals at their recorded locations. The case uses paths and SHA-256 hashes to find and check these sources. Keep the `cyaudiolab-assets/` folder beside the manifest to preserve the derived excerpts and any copied C2PA sidecars.

## Replay and export {#replay}

Reopen the saved JSON and choose **Replay case**. The replay checks the sources and derived files and reruns the recorded measurements. Inspect the **Replay** tab for expected and observed SHA-256 hashes, the status of each analysis and its differences.

A difference gives the recorded value, the recalculated value and the effective tolerance. The report distinguishes a measurement mismatch from a blocked or unavailable analysis. If you cancel, the active replay stops at its next checkpoint.

Use **Export HTML report** for a readable dossier and **Export replay JSON** to keep a machine-readable replay audit. Keep the JSON manifest for reopening the case.
