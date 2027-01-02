'use strict';
// What the public host (Cloudflare Pages) makes of an address: for the test hosts that serve the staged site. A test host that is kinder than the real one hides what a visitor meets:
// for two weeks no visitor got the offline worker, because one file of its list was answered with a redirect there and by none of ours.
//
//   const pagesHost = require('.../tools/pwa/pages_host.cjs');
//   pagesHost(SITE, 'admin/index.html')   ->  { status: 308, to: 'admin/' }              the address, without a leading slash and without a query (the host keeps the query)
//   pagesHost(SITE, 'app.js')             ->  { status: 200, file: '<SITE>/app.js' }
//   pagesHost(SITE, 'nothing.js')         ->  { status: 404, file: '<SITE>/404.html' }   or, for a site without that page, { status: 200, file: '<SITE>/index.html' }
//
// Asked of the host on 2027-01-02: index.html leads to its folder when it is there, index always; a folder without its slash gets one; an address that is not there gives the start page with
// 200 when the site has no 404.html. From its documentation (the site had no such page then): NAME.html leads to NAME, NAME/ to NAME when there is a NAME.html, and 404.html comes with 404.
const fs = require('fs');
const path = require('path');

const OWN = new Set(['_headers', '_redirects', '_routes.json', '_worker.js']);   // the host's own files: it reads them and serves none

module.exports = function pagesHost(site, rel) {
  const there = (r) => { const f = path.join(site, r); return f.startsWith(site + path.sep) && !OWN.has(r) && fs.existsSync(f) && fs.statSync(f).isFile(); };
  const leads = (to) => ({ status: 308, to }), gives = (r) => ({ status: 200, file: path.join(site, r) });
  const index = /^((?:.*\/)?)index(\.html|\/)?$/.exec(rel);
  if (index && (index[2] !== '.html' || there(rel))) return leads(index[1]);
  if (rel === '' || rel.endsWith('/')) {
    if (there(rel + 'index.html')) return gives(rel + 'index.html');
    if (rel !== '' && there(rel.slice(0, -1) + '.html')) return leads(rel.slice(0, -1));
  } else {
    if (rel.endsWith('.html') && there(rel)) return leads(rel.slice(0, -5));
    if (there(rel)) return gives(rel);
    if (there(rel + '.html')) return gives(rel + '.html');
    if (there(rel + '/index.html')) return leads(rel + '/');
  }
  return there('404.html') ? { status: 404, file: path.join(site, '404.html') } : gives('index.html');
};
