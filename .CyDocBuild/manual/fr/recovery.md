---
id: recovery
title: Reprendre et gérer les erreurs
description: Interpréter les états finaux, récupérer les partiels et réconcilier une confirmation manquante.
section: Guides pratiques
parent: transfers
order: 40
previous: transfers#progress
next: troubleshooting#choose
kind: guide
sourceRevision: 2
---

## Confirmation finale {#confirmation}

Le récepteur vérifie les blocs avant leur écriture, effectue la vérification finale optionnelle du fichier, puis place les fichiers terminés à destination. Lorsque tous les fichiers sont finalisés, il envoie `Complete` et publie `Completed`. L’émetteur ne publie `Completed` qu’après réception de ce message.

| Résultat | Signification pour l’application |
| --- | --- |
| `Completed` côté récepteur | Tous les fichiers de destination sont finalisés. |
| `Completed` côté émetteur | Le récepteur a confirmé la finalisation. |
| `Failed / CompletionUnconfirmed` côté émetteur | Tous les blocs ont été remis au transport, puis la connexion ou un flux a été perdu avant confirmation. Le récepteur peut avoir terminé, ou il peut encore lui manquer des données. |
| `Failed / Disconnected` | La connexion a été perdue avant la phase de confirmation côté émetteur, ou la réception a été interrompue. |
| `Cancelled / Rejected` | Le récepteur a refusé l’offre. |
| `Cancelled / CancelledByPeer` | L’autre application a annulé le transfert. |

Ne transformez pas `CompletionUnconfirmed` en succès à partir du seul compteur d’octets. Proposez une nouvelle tentative avec le même contenu source et la même destination. Avec `skipIdenticalExistingFiles`, les fichiers terminés identiques sont vérifiés et réutilisés ; seuls les blocs manquants sont transmis. Une destination déjà complète peut donc confirmer la tentative sans renvoi de charge utile fichier. Chaque tentative possède un nouvel identifiant de transfert.

## Fichiers partiels et annulation {#partials}

Un fichier inachevé utilise `.cypsend.part` et `.cypsend.state` à côté de sa destination prévue. L’état indique les blocs vérifiés présents et identifie le contenu exact du fichier. Conservez les deux fichiers pour permettre la reprise. `verifyPartialDataOnResume` revérifie les blocs annoncés ; laissez cette option active après un crash ou une modification du stockage.

Les échecs conservent les fichiers partiels. L’annulation locale ou distante les supprime par défaut ; activez `keepPartialFilesOnCancel` pour les garder. Une modification des sources invalide la réutilisation si les empreintes diffèrent. Avec `skipIdenticalExistingFiles`, les fichiers identiques déjà finalisés comptent également comme reçus.

`ConflictPolicy::Rename` préserve un fichier existant différent et choisit un nom libre. `Overwrite` le remplace. Choisissez le comportement attendu par l’utilisateur avant d’accepter une offre.

## Présenter les erreurs utiles {#errors}

Consultez `error()` et `errorMessage()` une fois la session terminée. `NoHasher` signale une configuration incomplète ; `SourceNotFound` et `SourceChanged` concernent les sources de l’émetteur. `IoError` et `InsufficientSpace` concernent le stockage. `IntegrityError` indique des échecs répétés de vérification des blocs ou de vérification finale d’un fichier. `ProtocolError` signale des messages malformés ; `RemoteError` contient le détail de l’échec du pair.

`offerTimeout` limite l’attente d’une offre sans réponse ; zéro attend indéfiniment. `ShuttingDown` indique l’arrêt du gestionnaire. L’annulation, le refus, les erreurs d’intégrité et les erreurs distantes gardent leur sens propre même si l’émetteur a déjà transmis tous les octets.

Pour suivre un diagnostic par symptôme et reconnaître une reprise réussie, consultez [Diagnostiquer un problème de transfert](doc:troubleshooting#choose).

## Confiance et sûreté de destination {#safety}

Le récepteur refuse les chemins absolus, les composants de remontée et les manifestes qui sortiraient de la destination. Gardez le contrôle applicatif des dossiers de destination ; ne traitez pas les annonces de découverte ou noms d’affichage comme des identités authentifiées. L’authentification et le chiffrement relèvent du backend de transport choisi.
