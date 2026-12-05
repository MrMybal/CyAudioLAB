---
id: updates
title: Installer, mettre à jour et déplacer une copie portable
description: Choisir un paquet, conserver ses données et migrer depuis l’ancienne version signée.
section: Référence
order: 45
previous: mcp
next:
kind: guide
sourceRevision: 4
---

## Choisir une distribution {#packages}

CyAudioLab 0.1.3 propose un installateur Windows x64 et un ZIP portable, ainsi que des paquets Ubuntu 24.04 x86_64 `.run`, `.deb` et ZIP portable. Téléchargez-les depuis la [release de l’application](https://github.com/MrMybal/CyAudioLAB/releases/tag/v0.1.3). Installez le `.deb` avec `sudo apt install ./CyAudioLab-0.1.3-linux-x64.deb` ; rendez le `.run` exécutable avant de le lancer directement. Conservez le format installé pour les mises à jour suivantes. Aucun dépôt APT éditeur n’est ajouté. Linux utilise les bibliothèques système FFmpeg 6 ; les paquets portables n’installent pas les prérequis système manquants.

## Choisir ou changer le dossier d’installation {#location}

L’assistant Windows propose `%LOCALAPPDATA%/Programs/CyAudioLab` ; le `.run` Linux propose `$HOME/.local/opt/CyAudioLab`. Le dossier final porte le vrai nom de l’application, sans suffixe d’installateur. Les deux assistants autorisent une autre destination choisie par vous, sous réserve des droits d’écriture. Program Files n’est pas imposé. Le `.deb` conserve son emplacement géré par APT `/opt/mrmybal.cyaudiolab` ; choisissez le `.run` pour sélectionner le dossier dans l’assistant.

La version 0.1.3 est une mise à jour recompilée avec Code Mode embarqué et documentation à la demande dans son serveur MCP. Elle ne déplace pas une installation existante, y compris dans un dossier personnalisé ou suffixé. Ses raccourcis et son entrée de désinstallation continuent de désigner cette installation. Enregistrez et sauvegardez les dossiers et données applicatives avant de changer d’emplacement. Utilisez la désinstallation standard de la copie installée en conservant configuration et données, puis lancez le setup vérifié vers une destination disponible ; restaurez au besoin les modèles et journaux depuis la sauvegarde. Ne renommez pas le dossier du programme installé et ne modifiez ni son reçu ni son registre. Une première installation refuse une cible non vide sans rapport : libérez la destination normale par la désinstallation prise en charge au lieu d’inventer un nouveau suffixe.

Les copies portables gardent leur procédure distincte de déplacement du dossier entier ci-dessous.

## Mode GitHub et téléchargements {#trust}

Cette release utilise explicitement le **mode GitHub** de CyInstaller : le dépôt configuré, HTTPS et les empreintes SHA-256 protègent le transfert et l’intégrité des fichiers. Elle ne comporte ni signature de release Ed25519 ni clé de signature. Une empreinte n’est pas une signature cryptographique indépendante de l’éditeur.

Les fichiers de release sont désormais publics et accessibles sans connexion. Les recherches et téléchargements en ligne de CyInstaller utilisent des requêtes non authentifiées vers le dépôt configuré ; aucun jeton GitHub n’est stocké dans CyAudioLab. Si l’accès est restreint à l’avenir, les mises à jour en ligne échoueront et il faudra obtenir les paquets hors ligne vérifiés depuis une session autorisée.

## Migrer une installation Ed25519 {#migration}

La version 0.1.0 a été distribuée avec une confiance Ed25519. Une copie installée avec cette politique refuse une mise à jour normale vers le mode GitHub non signé ; remplacer update.json ou le moteur n’autorise pas l’abaissement de cette politique. Les paquets 0.1.1 préparés localement utilisaient aussi l’ancienne politique.

1. Enregistrez et fermez tous les dossiers. Sauvegardez leur JSON, leurs fichiers associés, les originaux audio et les données de l’application hors de l’installation.
2. Utilisez la désinstallation standard de l’ancienne copie et **conservez la configuration et les données**. Ne choisissez ni désinstallation complète ni suppression des données. Les données Windows restent dans `%APPDATA%/CyLabs/CyAudioLab` ; celles de Linux dans `${XDG_DATA_HOME:-$HOME/.local/share}/CyLabs/CyAudioLab`.
3. Lancez l’installateur hors ligne 0.1.3 pour une nouvelle installation dans le répertoire de programme désormais vide. L’identifiant et les chemins de données restent inchangés.
4. Restaurez au besoin les modèles locaux et journaux depuis la sauvegarde : la désinstallation standard conserve la configuration et les données des dossiers, mais supprime les répertoires classés comme cache ou journaux. Restaurez uniquement les données applicatives, jamais l’ancien état `_cyinstall/`. Rouvrez un dossier sauvegardé et vérifiez-le avant de retirer la sauvegarde.

Pour une ancienne copie portable, extrayez 0.1.3 dans un autre dossier vide. Copiez uniquement votre `UserData/` et vos dossiers d’investigation selon le besoin ; ne recopiez ni l’ancien `_cyinstall/`, ni son reçu, ni ses exécutables. Gardez l’ancienne copie et la sauvegarde jusqu’à l’ouverture et la vérification des dossiers dans la nouvelle. Il s’agit d’une réinstallation explicite, pas d’un abaissement automatique de confiance.

## Mettre à jour cette copie {#update}

**Aide → Rechercher des mises à jour** ouvre la fenêtre CyInstaller du répertoire `_cyinstall/` de cette copie. Elle gère recherche, téléchargement, vérification et application ; l’application reste utilisable si vous choisissez Plus tard. Enregistrez le travail et acceptez la fermeture normale lors de l’application. La nouvelle application traite `--cy-updated-from` et confirme son démarrage après initialisation. Un échec de recherche est présenté comme une erreur, pas comme « à jour ».

Les mises à jour préservent les dossiers de données déclarés et refusent les fichiers dont le SHA-256 est incorrect. CyInstaller conserve une version gérée précédente du programme pour un retour arrière lorsqu’elle est disponible. Gardez une sauvegarde externe des pièces et dossiers, indépendamment de ce retour arrière du programme.

## Déplacer une copie portable {#portable}

Fermez-la, puis déplacez **le dossier extrait entier**. Son moteur `_cyinstall/` et son `UserData/` l’accompagnent. Réglages, modèles locaux, plugins et journaux restent sous `UserData/` ; une option explicite `--data-dir` reste prioritaire. Les liens symboliques envoyant les données portables par défaut hors de la copie sont refusés.

Deux dossiers portables et une édition installée ont des états de mise à jour et des réglages locaux distincts. Mettre à jour ou restaurer une copie ne doit pas remplacer l’autre. Déplacer l’application n’embarque pas les originaux référencés par un dossier : gardez leurs chemins accessibles. Les favoris du lecteur appartiennent au navigateur et sont distincts des annotations du dossier.
