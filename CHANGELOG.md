# Journal des versions

## [0.1.3] - 2026-12-05

- Code Mode embarqué et index documentaire à la demande activés dans la configuration livrée.
- Binaires Windows/Linux reconstruits localement, serveur CyAudioLabMCP inclus dans les mises à jour.
- Intégration de CyMCPSDK 0.8.0 : découverte complète des plugins,
  catégories et comptes, grep natif paginé, documentation différée et Code Mode
  JavaScript embarqué. Serveur MCP natif sur stdio pour les CLI.
- Politiques, schémas, annulations et propriétaires des résultats conservés ;
  traces CyInsight partagées et optionnelles, exemples et tests parallèles.

## [0.1.2] - 2026-11-28

- Paquetage corrigé le 2026-11-29 sans recompilation : dossier CyAudioLab conservé, choix explicite de l’emplacement, réutilisation des binaires 0.1.2 et guide de déplacement des installations.

- Moteurs officiels CyInstaller actualisés, vérifiés par SHA-256 avant utilisation.
- Mode de distribution GitHub explicite sans clé ni signature Ed25519 ; migration manuelle documentée depuis les anciennes installations signées.
- Installateur Windows, installateurs Linux .run et .deb produits sous WSL, archives portables et payloads de mise à jour Windows/Linux.
- Conservation des données, démarrage confirmé et retour arrière gérés par le moteur local de chaque copie.
- Manuel CyDoc anglais/français, liens de téléchargement et limites du dépôt de distribution privé actualisés.

## [0.1.1] - 2026-11-28

- Portage natif Ubuntu 24.04 x86_64, installateur Linux et éditions portables Windows/Linux avec données locales dans UserData.
- Client C++ CyModelHub pour les modèles partagés et importation locale vérifiée.
- Correction de la durée de vie de l’identifiant lors de la suppression d’une annotation, pour conserver un historique de dossier valide.
- Manuel bilingue actualisé vers CyDoc 0.2.0, tutoriels guidés, dépannage, schémas et graphe de parcours.
- Paquetages locaux signés avec CyInstaller et sommes SHA-256.

## [0.1.0] - 2026-11-26

- Application Windows pour l’investigation audio et le rejeu des analyses.
- Zoom de la forme d’onde à l’échantillon et recalcul du spectrogramme sur la zone visible.
- Installation Windows et mises à jour signées avec CyInstaller.
