# CyAudioLab 0.1.3

[English](VERSION.md)

**En développement.** Le dépôt contient le moteur C++20, les panneaux CyUI intégrables et l’application de bureau autonome. Les builds Windows x64 et Ubuntu 24.04 x86_64 ont été testés localement, Linux étant compilé sous WSL. Les contrôles couvrent ouverture audio, analyse, enregistrement et réouverture du dossier, rejeu, export et lecture via une sortie SDL de test. Les installateurs et distributions portables sont testés dans des profils isolés ; le rendu Linux est exercé sous Xvfb.

## Changements de la version 0.1.3

- Code Mode JavaScript embarqué activé dans le serveur MCP livré, sans Node.js ni shell.
- Index documentaire à la demande activé ; guide IA et référence MCP lisibles explicitement, liens CyDoc adaptés à l’installation.
- Découverte des fonctions et catégories, grep natif paginé, politiques, schémas, annulations et résultats privés conservés.
- Serveur `CyAudioLabMCP` et configuration `mcp-host.json` inclus dans les paquets Windows/Linux, recompilés localement.
- Les fonctions de bureau, modèles, plugins et dossiers d’enquête de 0.1.2 restent disponibles. La politique de mise à jour CyInstaller reste en mode GitHub.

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
