# CyAudioLab 0.1.2

[English](VERSION.md)

**En développement.** Le dépôt contient le moteur C++20, les panneaux CyUI intégrables et l’application de bureau autonome. Les builds Windows x64 et Ubuntu 24.04 x86_64 ont été testés localement, Linux étant compilé sous WSL. Les contrôles couvrent ouverture audio, analyse, enregistrement et réouverture du dossier, rejeu, export et lecture via une sortie SDL de test. Les installateurs et distributions portables sont testés dans des profils isolés ; le rendu Linux est exercé sous Xvfb.

Correction du paquetage (2026-11-29) : les binaires et la version de l’application restent inchangés. Les installateurs autorisent explicitement un dossier personnalisé et conservent le dossier CyAudioLab ainsi que son parent habituel.

## Changements de la version 0.1.2

- Moteurs officiels CyInstaller vérifiés par SHA-256 ; mode GitHub explicite sans clé de signature.
- Installateur Windows, Linux .run/.deb et éditions portables ; aucun dépôt APT éditeur.
- Réinstallation avec conservation des données pour les anciennes installations Ed25519 ; les fichiers de release sont désormais lisibles anonymement pour les mises à jour en ligne.

Les fonctions suivantes, préparées avec la version 0.1.1, sont incluses :


- Compilation native Ubuntu 24.04 x86_64 et paquetage d’un installateur Linux.
- Correction de la suppression d’annotation qui conservait un identifiant emprunté après effacement de son stockage, ce qui pouvait corrompre l’historique du dossier.
- Les éditions portables Windows et Linux conservent réglages, modèles locaux, plugins et journaux dans `UserData/` à côté de l’application. Extrayez toute l’archive dans un dossier accessible en écriture avant de lancer l’exécutable.
- Accès aux modèles partagés par le client C++ CyModelHub, avec importation locale pour travailler hors ligne.
- Manuel bilingue CyDoc 0.2.0 : tutoriels guidés, dépannage par symptôme, graphe d’investigation avec liens et schéma des fichiers du dossier.

## Limites actuelles

- Les formats pris en charge dépendent des démultiplexeurs et décodeurs activés dans FFmpeg.
- C2PA et la détection de voix de synthèse demandent leurs options de compilation respectives. Le modèle AASIST évalue une sélection de parole et renvoie un score ou un résultat non concluant.
- L’application charge en détail les 30 premières secondes et trace un navigateur de toute la piste. Une vue détaillée couvre au plus environ 12 millions de trames (environ 4 minutes à 48 kHz) ; choisissez une autre plage dans le navigateur pour examiner la suite. Le PCM non compressé (WAV, W64, AIFF) est lu directement à la position voulue ; les formats compressés sont décodés depuis leur début.
- La réduction de bruit, la normalisation, le gain et la vitesse ne servent qu’à l’écoute. La vitesse modifie aussi la hauteur du son.
- La chaîne de traitements et les régions du spectrogramme sont des aides à l’écoute. Les extraits traités enregistrés dans un dossier sont des fichiers dérivés, vérifiés par recalcul ; ce ne sont pas des pièces.
- Les résultats des plugins ne se rejouent qu’avec le même plugin et la même version (et le même fichier pour un plugin externe) ; sinon ils sont signalés comme indisponibles. Les résumés, détails et remarques des plugins sont en anglais.
- L’historique de compression détecte les grilles de trames MP3 et AAC aux débits courants ; le 320 kbit/s, un rééchantillonnage ou un bruit ajouté peuvent les masquer. Les formants, l’activité vocale et la sonie sont des mesures indicatives, non certifiées.
- Les manifestes référencent les fichiers audio originaux. Conservez leur emplacement enregistré et joignez les pièces du dossier au manifeste pour partager les fichiers dérivés.

[Tickets](https://github.com/MrMybal/CyAudioLAB/issues) · [Guide de compilation](app/README.md)
