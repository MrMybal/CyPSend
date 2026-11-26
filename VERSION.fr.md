# CyPSend 0.1.0

**EN DÉVELOPPEMENT — distribution source.** L’API et le protocole `cypsend/1.0` peuvent changer entre deux versions mineures.

## Fonctionnalités disponibles

- Offres de fichiers et dossiers avec consentement du récepteur, hachage des blocs et fichiers, partiels réutilisables et notifications de progression.
- Flux parallèles, pause/reprise, annulation et plafonds de débit adaptatifs sur une session CyTransport.
- Modules optionnels BLAKE3, compression Zstandard et découverte mDNS IPv4.
- Une erreur émetteur distincte, `CompletionUnconfirmed`, lorsque tous les blocs ont été envoyés mais que la confirmation finale du récepteur reste indisponible après une coupure. Une nouvelle tentative peut réutiliser les fichiers déjà vérifiés.
- Un manuel hors ligne anglais/français dans `Documentation/Documentation.html`.

## Limites connues

- Les exemples de transfert utilisent CyTransport Loopback. L’application qui intègre la bibliothèque doit fournir un véritable backend réseau.
- Un thread par session effectue E/S fichiers, hachage et compression. Les sources sont lues pour le manifeste, puis à nouveau pour l’envoi.
- La progression émetteur compte les octets remis au transport ; le succès final exige la confirmation du récepteur.
- mDNS est limité à IPv4. Permissions, attributs étendus et liens symboliques ne sont pas transférés.
- Le déploiement sur appareil Android et l’intégration macOS restent à valider. Aucun binaire applicatif précompilé n’est fourni.

Le [manuel](Documentation/Documentation.html#/fr/overview) explique l’intégration et la reprise. Utilisez le [suivi des problèmes](https://github.com/MrMybal/CyPSend/issues) pour signaler un défaut ; cette version ne publie pas de liste séparée détaillant chaque bug.
