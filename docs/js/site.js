(function () {
  var COLOURS = {
    cyan:   { name: "Cyan", bg0: "#2b2f31", bg1: "#101415", pn: "#191d1e", bx: "#131718", ac: "#4ccce6", a2: "#9de3f1", dk: "#0f1a1d", hv: "#304348" },
    blue:   { name: "Blue", bg0: "#2c2e32", bg1: "#111316", pn: "#1a1c1f", bx: "#141619", ac: "#70b8ff", a2: "#b0d8ff", dk: "#12181f", hv: "#35404b" },
    violet: { name: "Violet", bg0: "#2e2e32", bg1: "#131316", pn: "#1c1b1f", bx: "#161619", ac: "#baa7ff", a2: "#d9cfff", dk: "#18171f", hv: "#403d4b" },
    pink:   { name: "Pink", bg0: "#302d31", bg1: "#151215", pn: "#1e1b1d", bx: "#181518", ac: "#ff8dcc", a2: "#ffc0e3", dk: "#1e141b", hv: "#4a3a44" },
    red:    { name: "Red", bg0: "#302d2f", bg1: "#151213", pn: "#1e1b1c", bx: "#181516", ac: "#ff9592", a2: "#ffc5c3", dk: "#1e1516", hv: "#4a3b3c" },
    orange: { name: "Orange", bg0: "#302d2d", bg1: "#151312", pn: "#1e1b1a", bx: "#181514", ac: "#ffa057", a2: "#ffcba3", dk: "#1e1611", hv: "#4a3c34" },
    amber:  { name: "Amber", bg0: "#302f2c", bg1: "#151410", pn: "#1e1d18", bx: "#181712", ac: "#ffca16", a2: "#ffe27f", dk: "#1e190c", hv: "#4a422a" },
    green:  { name: "Green", bg0: "#2b2f2f", bg1: "#101413", pn: "#181d1c", bx: "#121716", ac: "#3dd68c", a2: "#94e9c0", dk: "#0e1a15", hv: "#2e443b" },
    teal:   { name: "Teal", bg0: "#292f30", bg1: "#0f1414", pn: "#171d1d", bx: "#111717", ac: "#0bd8b6", a2: "#79ead7", dk: "#0a1b19", hv: "#274441" }
  };
  var KEY = "vaporvisor-colour", FIRST = "cyan";

  function load() {
    var m = /[?&]colour=([a-z]+)/.exec(window.location.search);
    if (m && COLOURS.hasOwnProperty(m[1])) return m[1];
    try { var c = window.localStorage.getItem(KEY); if (c && COLOURS.hasOwnProperty(c)) return c; } catch (e) {}
    return FIRST;
  }

  function save(c) {
    try { window.localStorage.setItem(KEY, c); } catch (e) {}
  }

  function apply(c) {
    var root = document.documentElement;
    Object.keys(COLOURS[c]).forEach(function (k) { if (k !== "name") root.style.setProperty("--" + k, COLOURS[c][k]); });
    document.querySelectorAll("img[data-shot]").forEach(function (img) {
      var src = "img/" + c + "/" + img.getAttribute("data-shot") + ".webp";
      if (img.getAttribute("src") !== src) img.src = src;
    });
    document.querySelectorAll(".swatch").forEach(function (b) {
      b.setAttribute("aria-pressed", b.getAttribute("data-colour") === c ? "true" : "false");
    });
    document.querySelectorAll("[data-colour-name]").forEach(function (el) { el.textContent = COLOURS[c].name; });
  }

  function buildSwatches() {
    document.querySelectorAll(".swatches").forEach(function (box) {
      Object.keys(COLOURS).forEach(function (c) {
        var b = document.createElement("button");
        b.type = "button";
        b.className = "swatch";
        b.setAttribute("data-colour", c);
        b.setAttribute("aria-label", COLOURS[c].name);
        b.title = COLOURS[c].name;
        b.style.setProperty("--sw", COLOURS[c].ac);
        b.addEventListener("click", function () { save(c); apply(c); });
        box.appendChild(b);
      });
    });
  }

  function buildTabs() {
    document.querySelectorAll("[data-tabs]").forEach(function (group) {
      var buttons = group.querySelectorAll("[role=tab]");
      buttons.forEach(function (btn) {
        btn.addEventListener("click", function () {
          buttons.forEach(function (o) {
            var on = o === btn;
            o.setAttribute("aria-selected", on ? "true" : "false");
            o.tabIndex = on ? 0 : -1;
            document.getElementById(o.getAttribute("aria-controls")).hidden = !on;
          });
        });
        btn.addEventListener("keydown", function (e) {
          if (e.key !== "ArrowRight" && e.key !== "ArrowLeft") return;
          var list = Array.prototype.slice.call(buttons), i = list.indexOf(btn);
          var next = list[(i + (e.key === "ArrowRight" ? 1 : list.length - 1)) % list.length];
          next.focus();
          next.click();
        });
      });
    });
  }

  function buildCallouts() {
    document.querySelectorAll(".annotated").forEach(function (fig) {
      var marks = fig.querySelectorAll(".mark"), items = document.querySelectorAll("[data-for='" + fig.id + "'] li");
      function hi(n, on) {
        marks.forEach(function (m) { if (m.getAttribute("data-n") === n) m.classList.toggle("on", on); });
        items.forEach(function (li) { if (li.getAttribute("data-n") === n) li.classList.toggle("on", on); });
      }
      marks.forEach(function (m) {
        m.addEventListener("mouseenter", function () { hi(m.getAttribute("data-n"), true); });
        m.addEventListener("mouseleave", function () { hi(m.getAttribute("data-n"), false); });
      });
      items.forEach(function (li) {
        li.addEventListener("mouseenter", function () { hi(li.getAttribute("data-n"), true); });
        li.addEventListener("mouseleave", function () { hi(li.getAttribute("data-n"), false); });
      });
    });
  }

  apply(load());
  document.addEventListener("DOMContentLoaded", function () {
    buildSwatches();
    apply(load());
    buildTabs();
    buildCallouts();
    latestRelease();
  });

  function latestRelease() {
    if (!window.fetch) return;
    fetch("https://api.github.com/repos/chmaha/vaporvisor/releases/latest", { headers: { Accept: "application/vnd.github+json" } })
      .then(function (r) { return r.ok ? r.json() : null; })
      .then(function (rel) {
        if (!rel || !rel.tag_name || !rel.assets) return;
        var version = rel.tag_name.replace(/^v/, "");
        document.querySelectorAll("[data-release=version]").forEach(function (el) { el.textContent = version; });
        rel.assets.forEach(function (a) {
          document.querySelectorAll("[data-asset]").forEach(function (el) {
            if (a.name.slice(-el.dataset.asset.length) === el.dataset.asset) el.href = a.browser_download_url;
          });
          document.querySelectorAll("[data-size]").forEach(function (el) {
            if (a.name.slice(-el.dataset.size.length) === el.dataset.size) el.textContent = Math.round(a.size / 1e6) + " MB";
          });
        });
      })
      .catch(function () {});
  }
})();
