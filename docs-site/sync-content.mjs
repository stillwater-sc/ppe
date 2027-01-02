#!/usr/bin/env node
/**
 * Syncs ALL documentation content from docs/ into Starlight's
 * src/content/docs/ tree.
 *
 * ARCHITECTURAL RULE: src/content/docs/ is 100% GENERATED.
 * -------------------------------------------------------
 * Every page -- whether "hand-written" or transformed from repo docs --
 * originates in docs/.  Nothing is ever authored directly in
 * src/content/docs/.  The entire directory is .gitignored.
 *
 * This eliminates the confusion where Claude Code (or humans) write content
 * into docs-site/src/content/docs/ instead of docs/, only to have it ignored by
 * .gitignore or overwritten by this script.
 *
 * Content categories:
 *   1. SITE pages  (docs/site/*.mdx) -- copied; only editUrl is added to their frontmatter
 *   2. SYNCED docs (docs/**\/*.md)   -- H1 extracted as title, frontmatter added,
 *                                       image paths & links rewritten
 *   3. ROOT files  (CHANGELOG.md, etc.) -- same transform as synced docs
 *
 * Run automatically via `npm run build` / `npm run dev`.
 */

import { readFileSync, writeFileSync, mkdirSync, existsSync, cpSync, rmSync } from 'fs';
import { dirname, join, posix } from 'path';

const REPO = join(import.meta.dirname, '..');
const DOCS = join(REPO, 'docs');
const OUT  = join(import.meta.dirname, 'src', 'content', 'docs');
const BASE = '/ppe';  // Astro base path

// "Edit page" must open the source, not the generated copy, so every page gets
// its own editUrl. Starlight would otherwise append the generated file's path.
const EDIT = 'https://github.com/stillwater-sc/ppe/edit/main';

// -- Site pages (MDX with Starlight components) --------------------
// These already contain frontmatter; only editUrl is added.
const SITE_FILES = {
  'site/index.mdx': 'index.mdx',
};

// -- Synced docs (source path relative to docs/ -> dest relative to content/docs/) --
const FILE_MAP = {
  // -- Getting Started ---------------------------------------------
  'getting-started/index.md':         'getting-started/index.md',
  'getting-started/build-options.md': 'getting-started/build-options.md',

  // -- Tools -------------------------------------------------------
  'tools/index.md':                  'tools/index.md',
  'tools/topology.md':               'tools/topology.md',
  'tools/memory-hierarchy.md':       'tools/memory-hierarchy.md',
  'tools/profiling.md':              'tools/profiling.md',
  'tools/layer-bandwidth.md':        'tools/layer-bandwidth.md',
  'tools/roofline.md':               'tools/roofline.md',
  'tools/blocking-study.md':         'tools/blocking-study.md',
  'tools/storage-hierarchy.md':      'tools/storage-hierarchy.md',
  'tools/network-hierarchy.md':      'tools/network-hierarchy.md',
  'tools/power-viruses.md':          'tools/power-viruses.md',
  'tools/platform-includes.md':      'tools/platform-includes.md',

  // -- Architecture ------------------------------------------------
  'architecture/index.md':            'architecture/index.md',

  // -- Studies -----------------------------------------------------
  'studies/index.md':                 'studies/index.md',
  'studies/compute-engine.md':        'studies/compute-engine.md',
  'studies/memory-hierarchy.md':      'studies/memory-hierarchy.md',
  'studies/layer-bandwidth.md':       'studies/layer-bandwidth.md',
  'studies/machine-balance.md':       'studies/machine-balance.md',
  'studies/cache-blocking.md':        'studies/cache-blocking.md',
  'studies/gpu-latency.md':           'studies/gpu-latency.md',
  'studies/storage.md':               'studies/storage.md',
  'studies/network.md':               'studies/network.md',

  // -- Visualization -----------------------------------------------
  'visualization/index.md':           'visualization/index.md',

  // -- Systems -----------------------------------------------------
  'systems/i7-12700k.md':             'systems/i7-12700k.md',
  'systems/ryzen-7-8845hs.md':        'systems/ryzen-7-8845hs.md',
  'systems/ryzen-9-8945hs.md':        'systems/ryzen-9-8945hs.md',
  'systems/jetson-orin-nano.md':      'systems/jetson-orin-nano.md',
  'systems/ventuno-q.md':             'systems/ventuno-q.md',
  'systems/mac-mini-m2.md':           'systems/mac-mini-m2.md',

  // -- Power -------------------------------------------------------
  'power/index.md':                   'power/index.md',
  'power/iq8275.md':                  'power/iq8275.md',
  'power/jetson-orin-nano.md':        'power/jetson-orin-nano.md',

  // -- Tracing -----------------------------------------------------
  'tracing/index.md':                 'tracing/index.md',

  // -- Plans -------------------------------------------------------
  'plans/first-application.md':       'plans/first-application.md',
};

// -- Root files (relative to repo root) ----------------------------
const ROOT_FILE_MAP = {
  'CHANGELOG.md': 'changelog.md',
};

// -- Link lookup ---------------------------------------------------

function buildLinkLookup() {
  const lookup = {};
  for (const [src, dest] of Object.entries(FILE_MAP)) {
    const slug = dest.replace(/\.md$/, '').replace(/\/index$/, '/');
    const url = `${BASE}/${slug.endsWith('/') ? slug : slug + '/'}`;
    lookup[src] = url;
    // Root files (ROOT_FILE_MAP) sit one level above docs/, so a link from one
    // of them into docs/ normalizes with a leading "../docs/". Register that
    // form too, so a root file can link to a docs/ page with a path that is
    // correct on GitHub *and* rewritten for the site.
    lookup[`../docs/${src}`] = url;
  }
  for (const [src, dest] of Object.entries(ROOT_FILE_MAP)) {
    const slug = dest.replace(/\.md$/, '').replace(/\/index$/, '/');
    lookup[`../${src}`] = `${BASE}/${slug.endsWith('/') ? slug : slug + '/'}`;
  }
  return lookup;
}

const LINK_LOOKUP = buildLinkLookup();

// -- Transforms ----------------------------------------------------

function rewriteLinks(content, srcRelative) {
  const srcDir = posix.dirname(srcRelative);
  // Match ](path.md) and ](path.md#anchor); the .md path is resolved via the
  // link lookup and a trailing #section anchor (if any) is preserved verbatim,
  // so cross-page section links survive the rewrite instead of 404-ing.
  return content.replace(/\]\(([^)#]+\.md)(#[^)]*)?\)/g, (match, target, anchor = '') => {
    if (target.startsWith('http://') || target.startsWith('https://')) return match;
    const resolved = posix.normalize(posix.join(srcDir, target));
    const url = LINK_LOOKUP[resolved];
    return url ? `](${url}${anchor})` : match;
  });
}

function extractTitle(content) {
  const match = content.match(/^#\s+(.+)$/m);
  return match ? match[1].trim() : 'Untitled';
}

function stripFirstHeading(content) {
  return content.replace(/^#\s+.+\n*/m, '');
}

function rewriteImagePaths(content) {
  // Source pages use a relative "../img/..." path so the images also render in
  // GitHub's raw markdown view (relative to docs/<section>/). Collapse any
  // leading "../" segments to the site-absolute "/ppe/img/..." for the built
  // site. A bare "img/..." (older convention) is still accepted via the * .
  return content
    .replace(/\]\((?:\.\.\/)*img\//g, `](${BASE}/img/`)
    .replace(/```bib/g, '```text');
}

function addFrontmatter(content, srcRelative) {
  const title = extractTitle(content);
  let body = stripFirstHeading(content);
  body = rewriteImagePaths(body);
  body = rewriteLinks(body, srcRelative);
  const safeTitle = title.replace(/\\/g, '\\\\').replace(/"/g, '\\"');
  const editUrl = `${EDIT}/${posix.normalize(posix.join('docs', srcRelative))}`;
  return `---\ntitle: "${safeTitle}"\neditUrl: ${editUrl}\n---\n\n${body}`;
}

// -- File operations -----------------------------------------------

function writeOut(destRelative, content) {
  const destPath = join(OUT, destRelative);
  mkdirSync(dirname(destPath), { recursive: true });
  writeFileSync(destPath, content);
}

function syncMarkdown(srcPath, srcRelative, destRelative) {
  if (!existsSync(srcPath)) {
    console.warn(`  SKIP (not found): ${srcPath}`);
    return;
  }
  const content = readFileSync(srcPath, 'utf-8');
  writeOut(destRelative, addFrontmatter(content, srcRelative));
}

function copySitePage(srcPath, srcRelative, destRelative) {
  if (!existsSync(srcPath)) {
    console.warn(`  SKIP (not found): ${srcPath}`);
    return;
  }
  const content = readFileSync(srcPath, 'utf-8');
  const opening = content.match(/^---(\r?\n)/);  // CRLF in a Windows checkout
  if (!opening) throw new Error(`${srcRelative}: no frontmatter`);
  const eol = opening[1];
  const body = content.slice(opening[0].length);
  writeOut(destRelative, `---${eol}editUrl: ${EDIT}/docs/${srcRelative}${eol}${body}`);
}

// -- Main ----------------------------------------------------------

// Clear stale Astro data store cache
const astroCache = join(import.meta.dirname, 'node_modules', '.astro');
if (existsSync(astroCache)) {
  rmSync(astroCache, { recursive: true });
}

// Wipe the entire output directory -- it's 100% generated
if (existsSync(OUT)) {
  rmSync(OUT, { recursive: true });
}
mkdirSync(OUT, { recursive: true });

console.log('Syncing docs/ -> docs-site/src/content/docs/ ...');

// 1. Copy site pages (MDX with components, already have frontmatter)
for (const [src, dest] of Object.entries(SITE_FILES)) {
  copySitePage(join(DOCS, src), src, dest);
  console.log(`  site: ${src} -> ${dest}`);
}

// 2. Copy images and example files. Pages link to them as ../img/..., which
//    rewriteImagePaths() turns into /ppe/img/....
const PUBLIC_IMG = join(import.meta.dirname, 'public', 'img');
rmSync(PUBLIC_IMG, { recursive: true, force: true });
if (existsSync(join(DOCS, 'img'))) {
  cpSync(join(DOCS, 'img'), PUBLIC_IMG, { recursive: true });
  console.log('  img:  img/ -> public/img/');
}

// 3. Sync docs/ markdown files (add frontmatter, rewrite links)
for (const [src, dest] of Object.entries(FILE_MAP)) {
  syncMarkdown(join(DOCS, src), src, dest);
  console.log(`  sync: ${src} -> ${dest}`);
}

// 4. Sync repo-root files
for (const [src, dest] of Object.entries(ROOT_FILE_MAP)) {
  syncMarkdown(join(REPO, src), `../${src}`, dest);
  console.log(`  root: ${src} -> ${dest}`);
}

// 4. Copy images to public/ (served as static assets at /ppe/img/)
const PUB = join(import.meta.dirname, 'public');
const imgSrc = join(DOCS, 'img');
const imgDest = join(PUB, 'img');
if (existsSync(imgSrc)) {
  mkdirSync(imgDest, { recursive: true });
  cpSync(imgSrc, imgDest, { recursive: true });
  console.log('  Copied docs/img/ -> public/img/');
}

console.log('Done.');
