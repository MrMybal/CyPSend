# Documentation tooling / Outillage de documentation

The published manual is `../Documentation/Documentation.html`; distribute the whole `Documentation/` directory. Its reader is CyDoc 0.2.0, built from commit `9837f815cdaa67e3206f68e15d04f4700f040dbf`. The pinned local package and its SHA-256 are recorded in `vendor/provenance.json`. The application remains CyPSend 0.1.0.

Use Node.js 22 or newer. From this directory:

```sh
npm ci --no-audit --no-fund
npm run build
npm run check
```

Edit `manual/en/` first and maintain complete matching pages in `manual/fr/`. Preserve page IDs and explicit anchors. Increment the English `revision` for content changes and update the French `sourceRevision` after translation. `parent` controls the tree; `previous` and `next` define the learning path. `reader.html` supplies the application's entry-page metadata; the stock CyDoc runtime stays unmodified. Update notices in `assets/notices/` when a dependency changes. Regenerate the export rather than editing its bundled files.

The check rebuilds and validates links, translation freshness, pinned package provenance, the legacy routes in `contracts/legacy-routes.json`, and DOM interactions against the generated offline bundle. Automatic network and resource loading are disabled. DOM checks do not verify native browser rendering or narrow-screen layout; review those in a local browser when the task permits it.

Keep private notes and temporary fixtures in the ignored `internal/` directory. Assistant instructions belong in the separate generated `Documentation/DocAI.md`, outside the reader's navigation and search. Consult the pinned package's `ai/README.md`, `ai/UPDATE.md`, `ai/INTEGRATION.md` and `ai/AUTHORING.md` for the CyDoc integration contract.

## Français

Le manuel publié est `../Documentation/Documentation.html` ; distribuez le dossier `Documentation/` entier. Le lecteur utilise CyDoc 0.2.0, issu du commit `9837f815cdaa67e3206f68e15d04f4700f040dbf`. Le paquet local figé et son SHA-256 figurent dans `vendor/provenance.json`. L’application reste CyPSend 0.1.0.

Utilisez Node.js 22 ou plus récent et les trois commandes ci-dessus depuis ce dossier. Modifiez d’abord `manual/en/`, puis maintenez les pages françaises complètes dans `manual/fr/`. Préservez les identifiants et ancres explicites. Incrémentez `revision` en anglais lorsque le contenu change ; actualisez `sourceRevision` en français après traduction. `parent` règle l’arborescence ; `previous` et `next` définissent le parcours. `reader.html` fournit les métadonnées de la page d’entrée ; le lecteur standard CyDoc reste intact. Actualisez les licences dans `assets/notices/` lors d’un changement de dépendance. Régénérez l’export au lieu de modifier ses fichiers assemblés.

La vérification régénère le manuel et contrôle les liens, l’actualité des traductions, la provenance du paquet figé, les anciennes adresses de `contracts/legacy-routes.json` et les interactions DOM du lecteur exporté. Le réseau et le chargement automatique des ressources sont désactivés. Ces contrôles DOM ne valident ni le rendu d’un navigateur natif ni la présentation sur écran étroit ; examinez-les dans un navigateur local lorsque la tâche le permet.

Gardez notes privées et fichiers temporaires dans `internal/`, ignoré par Git. Les instructions pour assistants restent dans le fichier généré séparé `Documentation/DocAI.md`, hors navigation et recherche. Les guides CyDoc cités ci-dessus décrivent les règles d’intégration.
