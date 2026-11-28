---
id: licenses
title: Licences et distribution
description: Retrouver la licence de la bibliothèque, les notices tierces et les conditions du lecteur.
section: Référence
order: 80
previous: reference#extensions
next: ""
kind: guide
sourceRevision: 2
---

## Licence de CyPSend {#license}

CyPSend est distribué sous licence MIT. Conservez son copyright et sa notice d’autorisation lors de la redistribution de copies ou de portions substantielles. Consultez le [texte MIT complet de CyPSend](assets/notices/CyPSend-MIT.txt).

## Composants {#components}

| Composant | Licence et périmètre |
| --- | --- |
| CyTransport 0.1 | [MIT](assets/notices/CyTransport-MIT.txt) ; contrat de transport séparé et backend Loopback optionnel. |
| BLAKE3 1.8.7 | [CC0-1.0 OR Apache-2.0 OR Apache-2.0 WITH LLVM-exception](assets/notices/blake3.txt) ; implémentation de hachage embarquée, utilisée sous CC0-1.0. |
| Zstandard 1.5.7 | [BSD-3-Clause](assets/notices/zstd.txt) ; compression optionnelle des blocs, selon l’alternative BSD. |
| mdns 1.4.3 | [Unlicense](assets/notices/mdns.txt) ; implémentation optionnelle de découverte LAN. |
| CyDoc 0.2.0 | [MIT](assets/notices/CyDoc-MIT.txt) ; ce lecteur de documentation, distinct du moteur C++ de transfert. |

Le fichier `third_party/manifest.json` des sources recense les dépôts amont, révisions et SHA-256 de chaque fichier C/C++ embarqué. Ce tableau est un index ; les notices complètes font référence. Joignez les notices applicables aux distributions liées, y compris aux archives statiques contenant les objets des dépendances.

## Distribuer le manuel {#manual}

Conservez ensemble `Documentation.html`, `DocAI.md` et le dossier `DocData` complet. Le lecteur s’ouvre depuis des fichiers locaux sans Node.js, compte ni serveur. Le même dossier peut être servi statiquement. Ses thèmes, sa recherche et ses traductions sont locaux.

Les lecteurs n’ont pas besoin de l’espace de génération distinct. La compilation Markdown et la coloration du code utilisent des paquets de génération dont les notices [marked](assets/notices/marked-MIT.txt), [PrismJS](assets/notices/PrismJS-MIT.txt) et [esbuild](assets/notices/esbuild-MIT.txt) sont incluses pour référence.
