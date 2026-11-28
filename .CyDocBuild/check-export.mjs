import assert from 'node:assert/strict';
import { readFileSync, existsSync, readdirSync, statSync } from 'node:fs';
import { dirname, resolve, relative, isAbsolute } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import vm from 'node:vm';
import { Window } from 'happy-dom';
import { createDocumentation, createLink, parseLink } from 'cydoc';

const base = dirname(fileURLToPath(import.meta.url));
const root = resolve(base, '..');
const output = resolve(root, 'Documentation');
const read = path => readFileSync(path, 'utf8');
const json = path => JSON.parse(read(path));
const data = json(resolve(output, 'DocData/manifest.json'));
const docs = createDocumentation(data);
const legacy = json(resolve(base, 'contracts/legacy-routes.json'));
const provenance = json(resolve(base, 'vendor/provenance.json'));
const entry = read(resolve(output, 'Documentation.html'));
const window = new Window({ settings: {
  disableJavaScriptFileLoading: true, enableJavaScriptEvaluation: false,
  enableImageFileLoading: false, enableCSSFileLoading: false
} });
const document = window.document;
let legacyAnchors = 0;
let links = 0;

function localFile(url, directory = output) {
  assert.ok(!/^(?:[a-z][\w+.-]*:|\/\/|\/|\\)/i.test(url), `Nonlocal asset: ${url}`);
  const path = resolve(directory, decodeURIComponent(url.split(/[?#]/)[0]));
  const delta = relative(output, path);
  assert.ok(delta && !delta.startsWith('..') && !isAbsolute(delta), `Asset escapes export: ${url}`);
  assert.ok(existsSync(path) && statSync(path).isFile(), `Missing asset: ${url}`);
}

function routeExists(href) {
  const route = parseLink(href, data.defaultLocale, 'overview');
  const resolved = docs.resolve(route.pageId, route.locale);
  assert.ok(resolved && !resolved.fallback, `Missing localized route: ${href}`);
  if (route.anchor) {
    const fragment = document.createElement('div');
    fragment.innerHTML = resolved.page.html;
    assert.ok([...fragment.querySelectorAll('[id]')].some(node => node.id === route.anchor), `Missing anchor: ${href}`);
  }
  links++;
}

function assetHashes(directory, prefix = '') {
  return readdirSync(directory, {withFileTypes: true}).flatMap(entry => {
    const path = resolve(directory, entry.name);
    const name = `${prefix}${entry.name}`;
    return entry.isDirectory() ? assetHashes(path, `${name}/`) : [[name, createHash('sha256').update(readFileSync(path)).digest('hex')]];
  }).sort(([a], [b]) => a.localeCompare(b));
}

try {
  assert.equal(json(resolve(base, 'node_modules/cydoc/package.json')).version, '0.2.0');
  assert.equal(provenance.commit, '9837f815cdaa67e3206f68e15d04f4700f040dbf');
  assert.equal(provenance.version, '0.2.0');
  assert.equal(createHash('sha256').update(readFileSync(resolve(base, 'vendor', provenance.archive))).digest('hex'), provenance.sha256);
  assert.equal(data.defaultLocale, 'en');
  assert.deepEqual(data.locales.map(locale => locale.code), ['en', 'fr']);
  assert.equal(data.pages.length, 18);
  assert.equal(new Set(data.pages.map(page => `${page.locale}:${page.id}`)).size, 18);
  const translations = json(resolve(output, 'DocData/translation-report.json'));
  for (const key of ['missing', 'outdated', 'untracked']) assert.deepEqual(translations[key], [], key);
  assert.equal(translations.current, 9);
  assert.deepEqual(assetHashes(resolve(output, 'DocData/assets')), assetHashes(resolve(base, 'assets')), 'Missing or stale exported assets');
  assert.deepEqual(readdirSync(output).sort(), ['DocAI.md', 'DocData', 'Documentation.html']);
  assert.deepEqual(readdirSync(resolve(output, 'DocData')).sort(), ['assets', 'data.js', 'manifest.json', 'translation-report.json', 'viewer.css', 'viewer.js']);

  for (const original of docs.pages('en')) {
    const translated = docs.resolve(original.id, 'fr');
    assert.ok(translated && !translated.fallback, `Incomplete French page: ${original.id}`);
    for (const key of ['parent', 'previous', 'next', 'order', 'kind']) assert.equal(translated.page[key], original[key], `${original.id}: ${key}`);
    assert.deepEqual(translated.page.headings.map(item => item.id), original.headings.map(item => item.id), original.id);
  }
  for (const page of data.pages) {
    assert.ok(page.description.trim() && page.text.trim(), `Empty page: ${page.id}`);
    assert.equal(page.kind, page.id === 'reference' ? 'api' : 'guide');
    assert.ok(!page.source && !page.sourcePageId, `Raw source listing: ${page.id}`);
    assert.doesNotMatch(page.html, /\.CyDocBuild|migration-0\.2\.0|9837f81|Documentation integration notes for coding assistants/);
    const fragment = document.createElement('div');
    fragment.innerHTML = page.html;
    for (const link of fragment.querySelectorAll('a[href]')) {
      const href = link.getAttribute('href');
      if (href.startsWith('#/')) routeExists(href);
      else if (href.startsWith('assets/')) localFile(href, resolve(output, 'DocData'));
    }
    for (const node of fragment.querySelectorAll('[src]')) localFile(node.getAttribute('src'), resolve(output, 'DocData'));
    for (const direction of ['previous', 'next']) {
      if (page[direction]) {
        const [pageId, anchor] = page[direction].split('#');
        routeExists(createLink({ locale: page.locale, pageId, anchor }));
      }
    }
    for (const section of page.searchSections) {
      assert.ok(page.headings.some(heading => heading.id === section.anchor));
      assert.ok(section.start >= 0 && section.end > section.start && section.end <= page.text.length);
    }
    for (const diagram of fragment.querySelectorAll('figure.diagram')) {
      const svg = diagram.querySelector('svg[role="img"]');
      assert.ok(svg.getAttribute('aria-label'));
      const explanation = fragment.querySelector(`[id="${svg.getAttribute('aria-describedby')}"]`);
      assert.ok(explanation?.querySelectorAll('li').length, `Diagram text alternative: ${page.id}`);
      assert.match(explanation.querySelector('summary').textContent, page.locale === 'fr' ? /explication du schéma/ : /diagram explanation/);
    }
  }
  for (const page of legacy.pages) {
    for (const anchor of page.anchors) {
      routeExists(createLink({ locale: page.locale, pageId: page.id, anchor }));
      legacyAnchors++;
    }
  }
  for (const locale of ['en', 'fr']) {
    const results = docs.search('CompletionUnconfirmed', locale, 30);
    assert.ok(results.some(result => result.page.id === 'troubleshooting' && result.anchor === 'confirmation'));
    for (const result of results) routeExists(createLink({ locale, pageId: result.page.id, anchor: result.anchor }));
    const api = docs.search('TransferManager', locale, 30, {kind: 'api'});
    assert.ok(api.length && api.every(result => result.page.id === 'reference'));
    const tutorial = docs.resolve('quickstart', locale).page;
    assert.match(tutorial.html, locale === 'fr' ? /Résultat attendu/ : /Expected result/);
    assert.match(tutorial.html, locale === 'fr' ? /Si cette étape échoue/ : /If this step fails/);
  }
  for (const [file, locale] of [['README.md', 'en'], ['README.fr.md', 'fr']]) {
    for (const match of read(resolve(root, file)).matchAll(/Documentation\/Documentation\.html(#[^\s)"]+)/g)) {
      assert.ok(match[1].startsWith(`#/${locale}/`));
      routeExists(match[1]);
    }
  }

  // Exercise the distributed classic-script bundle with all automatic loading disabled.
  // This checks DOM behavior and file packaging, not native layout or browser rendering.
  document.write(entry);
  const scripts = [...document.querySelectorAll('script')];
  assert.deepEqual(scripts.map(script => script.getAttribute('src')), ['DocData/data.js', 'DocData/viewer.js']);
  for (const script of scripts) assert.ok(!script.hasAttribute('type'));
  for (const node of document.querySelectorAll('script[src],link[href]')) localFile(node.getAttribute('src') || node.getAttribute('href'));
  const location = {hash: '#/en/overview', get href() {return `file:///CyPSend/Documentation.html${this.hash}`;}};
  const network = [];
  const forbiddenNetwork = url => {network.push(String(url)); throw new Error(`Unexpected network access: ${url}`);};
  const context = vm.createContext({
    window, document, location, navigator: window.navigator, localStorage: window.localStorage,
    AbortController: window.AbortController, ResizeObserver: window.ResizeObserver,
    IntersectionObserver: window.IntersectionObserver, matchMedia: window.matchMedia.bind(window),
    requestAnimationFrame: window.requestAnimationFrame.bind(window), cancelAnimationFrame: window.cancelAnimationFrame.bind(window),
    setTimeout: window.setTimeout.bind(window), clearTimeout: window.clearTimeout.bind(window),
    getComputedStyle: window.getComputedStyle.bind(window), URL, URLSearchParams, console,
    fetch: forbiddenNetwork, XMLHttpRequest: class {constructor() {forbiddenNetwork('XMLHttpRequest');}},
    WebSocket: class {constructor() {forbiddenNetwork('WebSocket');}}
  });
  for (const script of scripts) vm.runInContext(read(resolve(output, script.getAttribute('src'))), context, {timeout: 5000});
  assert.deepEqual(JSON.parse(JSON.stringify(context.CYDOC_DATA)), data);
  assert.deepEqual(JSON.parse(JSON.stringify(context.CYDOC_OPTIONS.modules)), []);
  const app = document.querySelector('#app');
  const navigate = hash => { location.hash = hash; window.dispatchEvent(new window.Event('hashchange')); };
  assert.equal(app.querySelector('article').lang, 'en');
  assert.equal(app.querySelector('.pagination-previous'), null);
  assert.equal(app.querySelector('.pagination-next').getAttribute('href'), '#/en/installation/build');
  for (const page of data.pages) {
    navigate(createLink({locale: page.locale, pageId: page.id}));
    assert.equal(app.querySelector('article').lang, page.locale);
    assert.equal(app.querySelector('.article-title h1').textContent, page.title);
    assert.equal(app.querySelector('.not-found,.locale-fallback'), null);
  }
  navigate('#/en/recovery/confirmation');
  const language = app.querySelector('.locale-control select');
  language.value = 'fr'; language.dispatchEvent(new window.Event('change'));
  assert.equal(location.hash, '#/fr/recovery/confirmation');
  window.dispatchEvent(new window.Event('hashchange'));
  assert.equal(document.activeElement.id, 'confirmation');
  assert.ok(app.querySelector('.page-breadcrumb a[href="#/fr/transfers"]'));
  assert.equal(app.querySelector('.pagination-next').getAttribute('href'), '#/fr/troubleshooting/choose');
  navigate('#/en/installation/code-2-L1');
  assert.equal(document.activeElement.id, 'code-2-L1');

  for (const locale of ['en', 'fr']) {
    navigate(`#/${locale}/quickstart`);
    const troubleshooting = [...app.querySelectorAll('article details')].find(node => /If this step fails|Si cette étape échoue/.test(node.textContent));
    assert.ok(troubleshooting && !troubleshooting.open);
    troubleshooting.open = true; assert.ok(troubleshooting.textContent.includes('CyTransport'));
    for (const id of ['overview', 'reference']) {
      navigate(`#/${locale}/${id}`);
      const svg = app.querySelector('article figure.diagram svg');
      const expand = app.querySelector('.diagram-expand');
      expand.focus(); expand.click();
      const dialog = app.querySelector('.diagram-dialog');
      assert.ok(dialog.open); assert.equal(dialog.querySelector('svg'), svg);
      dialog.dispatchEvent(new window.Event('cancel', {cancelable: true}));
      assert.ok(!dialog.open); assert.equal(app.querySelector('article figure.diagram svg'), svg);
      assert.equal(document.activeElement, expand);
    }
    const search = app.querySelector('[data-header-search]');
    search.value = 'CompletionUnconfirmed'; search.dispatchEvent(new window.Event('input'));
    assert.ok(app.querySelector('.search-dialog').open);
    assert.ok(app.querySelector(`.search-results a[href="#/${locale}/troubleshooting/confirmation"]`));
    const kind = app.querySelector('[data-search-kind]');
    kind.value = 'api'; kind.dispatchEvent(new window.Event('change', {bubbles: true}));
    assert.ok([...app.querySelectorAll('.search-results a')].every(link => link.getAttribute('href').startsWith(`#/${locale}/reference`)));
    app.querySelector('[data-reset-search-filters]').click();
    assert.equal(kind.value, '');
    assert.ok(app.querySelector(`.search-results a[href="#/${locale}/troubleshooting/confirmation"]`));
    app.querySelector('.search-close').click();
    assert.ok(!app.querySelector('.search-dialog').open);
  }
  assert.deepEqual(network, []);
  assert.equal(document.querySelectorAll('script').length, 2);
  assert.ok(existsSync(resolve(output, 'DocAI.md')));
  assert.ok(data.pages.every(page => !/^docai$/i.test(page.id)));
  assert.doesNotMatch(data.pages.map(page => `${page.title} ${page.text}`).join('\n'), /check-export\.mjs|npm (?:ci|run build)|This file is for assistants/);
  assert.ok(!readdirSync(output).includes('.CyDocBuild'));
  console.log(`CyPSend export: 18 localized pages, ${legacyAnchors} legacy anchors, ${links} links checked; offline bundle, navigation, language switch, search and diagrams passed (DOM fixtures).`);
} finally {
  await window.happyDOM.abort();
  window.close();
}
