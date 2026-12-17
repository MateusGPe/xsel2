import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';
import mermaid from 'astro-mermaid';
import remarkGithubBlockquoteAlert from 'remark-github-blockquote-alert';
import fs from 'node:fs';

const xsel2Grammar = JSON.parse(
  fs.readFileSync(new URL('./src/grammars/xsel2.tmLanguage.json', import.meta.url), 'utf8')
);

export default defineConfig({
  site: 'https://MateusGPe.github.io',
  base: '/xsel2',
  markdown: {
    remarkPlugins: [remarkGithubBlockquoteAlert],
  },
  integrations: [
    mermaid({
      autoTheme: true,
    }),
    starlight({
      title: 'xsel2',
      logo: {
        src: './src/assets/xsel2-logo.svg',
        alt: 'xsel2',
      },
      favicon: '/favicon.svg',
      description:
        'Declarative, compiled HTML/XML & JSON extraction pipelines in C++20, Python, and WebAssembly.',
      expressiveCode: {
        shiki: {
          langs: [xsel2Grammar],
        },
      },
      social: {
        github: 'https://github.com/MateusGPe/xsel2',
      },
      components: {
        Banner: './src/components/EidosBanner.astro',
      },
      customCss: ['./src/styles/custom.css'],
      sidebar: [
        {
          label: 'Getting Started',
          items: [
            { label: 'Quickstart', slug: 'quickstart' },
            { label: 'Features', slug: 'features' },
            { label: 'Eidos (Zero-Selector Extraction)', slug: 'eidos' },
          ],
        },
        {
          label: 'xsel2 DSL',
          items: [
            { label: 'Mental Model & Execution', slug: 'dsl/mental-model' },
            { label: 'Grammar & Control Flow', slug: 'dsl/grammar-and-control-flow' },
            {
              label: 'Pipeline Steps Reference',
              collapsed: false,
              items: [
                { label: 'Overview & Quick Index', slug: 'dsl/steps-reference' },
                { label: 'DOM, XPath & Metadata', slug: 'dsl/steps/dom-and-selection' },
                { label: 'Text, Regex, URLs & Parsing', slug: 'dsl/steps/text-regex-and-urls' },
                { label: 'JS Digger, JSON, CSV & QuickJS', slug: 'dsl/steps/js-json-and-csv' },
                { label: 'Control Flow, Slots & Debugging', slug: 'dsl/steps/control-flow-and-debugging' },
              ],
            },
          ],
        },
        {
          label: 'Cookbook & Recipes',
          items: [
            { label: 'E-Commerce Product Scraping', slug: 'recipes/ecommerce-scraping' },
            { label: 'Embedded JS State & Hydration', slug: 'recipes/js-state-and-hydration' },
            { label: 'Tables, Metadata & Batching', slug: 'recipes/tables-metadata-and-batching' },
          ],
        },
        {
          label: 'Interfaces',
          items: [
            { label: 'CLI (xsel2)', slug: 'cli' },
            { label: 'Python (scraperpy)', slug: 'python' },
            { label: 'C++20 API', slug: 'cpp-api' },
          ],
        },
        {
          label: 'Interactive',
          items: [
            { label: 'WASM Playground', slug: 'playground' },
          ],
        },
      ],
    }),
  ],
});
