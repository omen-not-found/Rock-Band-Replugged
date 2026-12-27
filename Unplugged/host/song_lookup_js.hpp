#pragma once
// Generated from tools/song_lookup.js (keep them the same): the script My Songs'
// FIND DETAILS runs with Node.js.
inline constexpr const char *kSongLookupJs = R"JS(// Song details from MusicBrainz for My Songs' FIND DETAILS:
//   node song_lookup.js "<title or file name>" "<artist, may be empty>"
// Prints one JSON line: {"matches":[{"title","artist","album","year","genres":[...]}...]} or {"error":"..."}.
// Sends only the title and artist typed in the fields. (Embedded in the port as a string; this file is its source.)
const UA = "RockbandReplugged/1.0 (game port song details)";
const [rawTitle = "", rawArtist = ""] = process.argv.slice(process.argv[1] && process.argv[1].endsWith(".js") ? 2 : 1);
const clean = s => s.replace(/[_.\p{Pd}]+/gu, " ").replace(/\s+/g, " ").trim();
const words = s => clean(s).toLowerCase().normalize("NFKD").replace(/[^\p{L}\p{N} ]/gu, "").split(" ").filter(Boolean);
const artist = /^unknown artist$/i.test(rawArtist.trim()) ? "" : rawArtist.trim();
const sleep = ms => new Promise(r => setTimeout(r, ms));
let last = 0;
async function get(url) {
  for (let attempt = 0; ; attempt++) {
    const wait = last + 1100 - Date.now();  // MusicBrainz: one request a second
    if (wait > 0) await sleep(wait);
    last = Date.now();
    const r = await fetch(url, { headers: { "User-Agent": UA, "Accept": "application/json" } });
    if (r.ok) return r.json();
    if ((r.status === 503 || r.status === 429) && attempt < 3) { await sleep(1500 * (attempt + 1)); continue; }
    throw new Error("MusicBrainz answered " + r.status);
  }
}
(async () => {
  const q = artist ? `${clean(rawTitle)} ${clean(artist)}` : clean(rawTitle);
  const want = new Set(words(q));
  const queries = ["dismax=true&query=" + encodeURIComponent(q)];
  const lucene = s => s.replace(/[+\-&|!(){}\[\]^"~*?:\\\/]/g, " ").trim();
  if (artist) queries.unshift("query=" + encodeURIComponent(`recording:"${lucene(clean(rawTitle))}" AND artist:(${lucene(artist)})`));
  else {
    // "Artist-Title" file names: try the first one to three words as the artist.
    const w = clean(rawTitle).split(" ");
    for (let k = 1; k <= Math.min(3, w.length - 1); k++)
      queries.splice(queries.length - 1, 0, "query=" + encodeURIComponent(`artist:(${lucene(w.slice(0, k).join(" "))}) AND recording:"${lucene(w.slice(k).join(" "))}"`));
  }
  const groups = new Map();
  for (const query of queries) {
    let data;
    try { data = await get("https://musicbrainz.org/ws/2/recording?fmt=json&limit=40&" + query); } catch (e) { if (!groups.size && query === queries[queries.length - 1]) throw e; continue; }
    for (const r of data.recordings || []) {
      const by = (r["artist-credit"] || []).map(c => c.name + (c.joinphrase || "")).join("").trim();
      const titleWords = words(r.title), artistWords = words(by);
      const have = new Set([...titleWords, ...artistWords]);
      let hit = 0; for (const w of want) if (have.has(w)) hit++;
      const extra = titleWords.filter(w => !want.has(w)).length + artistWords.filter(w => !want.has(w)).length;
      const artistNamed = artistWords.length && artistWords.every(w => want.has(w));
      const key = titleWords.join(" ") + "\u0000" + artistWords.join(" ");
      const g = groups.get(key) || { title: r.title, artist: by, album: "", year: 0, base: -9, releases: 0,
                                    artistId: ((r["artist-credit"] || [])[0] || {}).artist?.id, albumPlain: -1 };
      // The artist typed in, when there is one, must be this one's.
      const typed = words(artist).filter(w => w !== "the" && w !== "band");
      const wrongArtist = typed.length && !typed.every(w => artistWords.includes(w));
      g.base = Math.max(g.base, hit / Math.max(1, want.size) - 0.1 * extra + (artistNamed && hit === want.size ? 0.4 : 0) - (wrongArtist ? 0.6 : 0));
      g.releases += (r.releases || []).length;
      let best = null;
      for (const rel of r.releases || []) {
        const rg = rel["release-group"] || {};
        // 2: an album, 1: a single, 0: anything else (compilations, live...)
        const plain = (rg["secondary-types"] || []).length ? 0 : rg["primary-type"] === "Album" ? 2 : rg["primary-type"] === "Single" ? 1 : 0;
        const date = rel.date || "";
        if (!best || plain > best.plain || (plain === best.plain && date && (!best.date || date < best.date))) best = { title: rel.title, date, plain };
      }
      const year = parseInt(((r["first-release-date"] || (best && best.date) || "")).slice(0, 4), 10) || 0;
      if (year && (!g.year || year < g.year)) g.year = year;
      const earlier = best && best.date && (!g.albumDate || best.date < g.albumDate);
      if (best && (!g.album || best.plain > g.albumPlain || (best.plain === g.albumPlain && earlier))) {
        g.album = best.title; g.albumPlain = best.plain; g.albumDate = best.date;
      }
      groups.set(key, g);
    }
    // Every word found, the artist among them, nothing extra: no need to ask again.
    if ([...groups.values()].some(g => g.base >= 1.35 && g.releases >= 3)) break;
  }
  for (const g of groups.values()) g.score = g.base + 0.05 * Math.log2(1 + g.releases);
  const matches = [...groups.values()].sort((a, b) => b.score - a.score).slice(0, 5);
  for (const m of matches.slice(0, 1)) {
    m.genres = [];
    if (!m.artistId) continue;
    try {
      const a = await get(`https://musicbrainz.org/ws/2/artist/${m.artistId}?fmt=json&inc=genres`);
      m.genres = (a.genres || []).sort((x, y) => (y.count || 0) - (x.count || 0)).map(x => x.name).slice(0, 6);
    } catch { }
  }
  // A compilation is not the song's album: leave the album to the player then.
  for (const m of matches) if (!m.albumPlain) m.album = "";
  for (const m of matches) { delete m.score; delete m.base; delete m.releases; delete m.artistId; delete m.albumPlain; delete m.albumDate; m.genres = m.genres || []; }
  // Plain dashes and quotes: the game's font has those.
  const plain = t => String(t).replace(/[\u2010-\u2015\u2212]/g, "-").replace(/[\u2018\u2019\u201b\u2032]/g, "'").replace(/[\u201c\u201d\u2033]/g, '"').replace(/\u2026/g, "...");
  for (const m of matches) for (const k of ["title", "artist", "album"]) m[k] = plain(m[k]);
  console.log(JSON.stringify({ matches }));
})().catch(e => console.log(JSON.stringify({ error: String(e.message || e) })));
)JS";
