# CyAudioLab 0.1.0

[English](VERSION.md)

**En développement.** Le dépôt contient le moteur C++20, les panneaux CyUI intégrables et l’application de bureau autonome. La compilation Windows x64 a été testée localement avec ouverture audio, analyse, enregistrement et réouverture du dossier, rejeu, export et lecture via une sortie SDL de test.

## Limites actuelles

- Les formats pris en charge dépendent des démultiplexeurs et décodeurs activés dans FFmpeg.
- C2PA et la détection de voix de synthèse demandent leurs options de compilation respectives. Le modèle AASIST évalue une sélection de parole et renvoie un score ou un résultat non concluant.
- L’application charge en détail les 30 premières secondes et trace un navigateur de toute la piste. Une vue détaillée couvre au plus environ 12 millions de trames (environ 4 minutes à 48 kHz) ; choisissez une autre plage dans le navigateur pour examiner la suite.
- Les manifestes référencent les fichiers audio originaux. Conservez leur emplacement enregistré et joignez les pièces du dossier au manifeste pour partager les fichiers dérivés.

[Tickets](https://github.com/MrMybal/CyAudioLAB/issues) · [Guide de compilation](app/README.md)
