// Return a JSON list of the visible text and icons in the document whose
// contrast with the background is below LIMIT. The checks cover the current
// state of the elements and the colors set by the :hover rules. BASE is the CSS
// color behind the document.
(function (base, limit) {
  const probe = document.createElement("span");
  probe.style.display = "none";
  document.documentElement.appendChild(probe);

  function parse(text) {
    if (!text || text === "transparent") {
      return [0, 0, 0, 0];
    }
    let match = text.match(/^rgba?\(([^)]*)\)$/);
    if (match) {
      const p = match[1].split(/[\s,\/]+/).filter(Boolean).map(parseFloat);
      return [p[0], p[1], p[2], p.length > 3 ? p[3] : 1];
    }
    match = text.match(/^color\(srgb\s+([^)]*)\)$/);
    if (match) {
      const p = match[1].split(/[\s\/]+/).filter(Boolean).map(parseFloat);
      return [p[0] * 255, p[1] * 255, p[2] * 255, p.length > 3 ? p[3] : 1];
    }
    return null;
  }

  function resolve(value) {
    probe.style.color = "";
    probe.style.color = value;
    return parse(getComputedStyle(probe).color);
  }

  function over(top, bottom) {
    const alpha = top[3] + bottom[3] * (1 - top[3]);
    if (alpha === 0) {
      return [0, 0, 0, 0];
    }
    const mix = i => (top[i] * top[3] + bottom[i] * bottom[3] * (1 - top[3])) / alpha;
    return [mix(0), mix(1), mix(2), alpha];
  }

  function luminance(c) {
    const f = v => {
      v /= 255;
      return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2]);
  }

  function ratio(a, b) {
    const x = luminance(a);
    const y = luminance(b);
    return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05);
  }

  function hex(c) {
    return "#" + c.slice(0, 3).map(v => Math.round(v).toString(16).padStart(2, "0")).join("");
  }

  const baseColor = (() => {
    const c = resolve(base) || [0, 0, 0, 1];
    return [c[0], c[1], c[2], 1];
  })();

  // OVERRIDES maps elements to the background colors of a hover rule.
  function background(el, overrides) {
    const layers = [];
    for (let e = el; e && e.nodeType === 1; e = e.parentElement) {
      const value = overrides.has(e) ? overrides.get(e)
            : parse(getComputedStyle(e).backgroundColor);
      if (value && value[3] > 0) {
        layers.push(value);
        if (value[3] >= 1) {
          break;
        }
      }
    }
    let c = baseColor;
    for (let i = layers.length - 1; i >= 0; i--) {
      c = over(layers[i], c);
    }
    return c;
  }

  // OPACITIES maps elements to the opacity of a hover rule.
  function opacity(el, opacities = new Map()) {
    let value = 1;
    for (let e = el; e && e.nodeType === 1; e = e.parentElement) {
      value *= opacities.has(e) ? opacities.get(e) : parseFloat(getComputedStyle(e).opacity);
    }
    return value;
  }

  function visible(el, opacities = new Map()) {
    if (!el.getClientRects().length) {
      return false;
    }
    const style = getComputedStyle(el);
    return style.visibility === "visible" && opacity(el, opacities) > 0.3;
  }

  function hasText(el) {
    for (const node of el.childNodes) {
      if (node.nodeType === 3 && node.textContent.trim()) {
        return true;
      }
    }
    // Radio buttons and checkboxes do not show their value.
    return ["TEXTAREA", "SELECT"].includes(el.tagName)
      || (el.tagName === "INPUT" && !["radio", "checkbox", "hidden"].includes(el.type));
  }

  function foreground(el, color) {
    if (el instanceof SVGElement) {
      const shape = el.matches("path, circle, rect, polygon, line, polyline, ellipse")
            ? el : el.querySelector("path, circle, rect, polygon, line, polyline, ellipse");
      if (!shape) {
        return null;
      }
      const style = getComputedStyle(shape);
      const paint = style.fill !== "none" ? style.fill : style.stroke;
      if (!paint || paint === "none") {
        return null;
      }
      // A paint equal to the text color is taken to be currentColor.
      return color && paint === style.color ? color : parse(paint);
    }
    return color || parse(getComputedStyle(el).color);
  }

  function describe(el) {
    const name = e => e.tagName.toLowerCase()
          + (e.id ? "#" + e.id : "")
          + (typeof e.className === "string" && e.className.trim()
             ? "." + e.className.trim().split(/\s+/).join(".") : "");
    return (el.parentElement ? name(el.parentElement) + " > " : "") + name(el);
  }

  const results = [];
  const seen = new Set();

  function check(el, state, color, overrides, opacities = new Map()) {
    const fg = foreground(el, color);
    if (!fg || fg[3] === 0) {
      return;
    }
    const bg = background(el, overrides);
    const alpha = fg[3] * opacity(el, opacities);
    const shown = over([fg[0], fg[1], fg[2], alpha], bg);
    const value = ratio(shown, bg);
    if (value >= limit) {
      return;
    }
    const entry = {
      state,
      element: describe(el),
      text: (el.value || el.textContent || "").trim().replace(/\s+/g, " ").slice(0, 40),
      fg: hex(shown),
      bg: hex(bg),
      ratio: Math.round(value * 100) / 100,
    };
    const key = [entry.state, entry.element, entry.fg, entry.bg].join("|");
    if (!seen.has(key)) {
      seen.add(key);
      results.push(entry);
    }
  }

  const elements = [...document.querySelectorAll("body *")]
        .filter(el => el !== probe && visible(el));
  for (const el of elements) {
    if (el instanceof SVGSVGElement || (!(el instanceof SVGElement) && hasText(el))) {
      check(el, "normal", null, new Map());
    }
  }

  function rules(list, out) {
    for (const rule of list) {
      if (rule.cssRules) {
        rules(rule.cssRules, out);
      }
      if (rule.selectorText && rule.selectorText.includes(":hover")) {
        out.push(rule);
      }
    }
    return out;
  }

  // Return the selectors of the list TEXT. Commas inside parentheses, as in
  // :not(a, b), do not separate selectors.
  function selectors(text) {
    const parts = [];
    let depth = 0;
    let start = 0;
    for (let i = 0; i < text.length; i++) {
      if (text[i] === "(") {
        depth++;
      } else if (text[i] === ")") {
        depth--;
      } else if (text[i] === "," && depth === 0) {
        parts.push(text.slice(start, i));
        start = i + 1;
      }
    }
    parts.push(text.slice(start));
    return parts;
  }

  const hoverRules = [];
  for (const sheet of document.styleSheets) {
    try {
      rules(sheet.cssRules, hoverRules);
    } catch (e) {
      // The rules of a sheet from another origin cannot be read.
    }
  }
  for (const rule of hoverRules) {
    const color = rule.style.getPropertyValue("color");
    const fill = rule.style.getPropertyValue("background-color")
          || rule.style.getPropertyValue("background");
    const fg = color ? resolve(color) : null;
    const bg = fill ? resolve(fill) : null;
    // A hover rule can show an element, such as a button that appears with
    // the hover of its row.
    const shownOpacity = rule.style.getPropertyValue("opacity");
    for (const part of selectors(rule.selectorText)) {
      if (!part.includes(":hover")) {
        continue;
      }
      const selector = part.replace(/:hover/g, "").trim() || "*";
      let matches = [];
      try {
        matches = [...document.querySelectorAll(selector)]
          .filter(el => visible(el, shownOpacity === "" ? new Map()
                                : new Map([[el, parseFloat(shownOpacity)]])))
          .slice(0, 20);
      } catch (e) {
        continue;
      }
      for (const el of matches) {
        const overrides = new Map();
        if (bg) {
          overrides.set(el, bg);
        }
        const opacities = new Map();
        if (shownOpacity !== "") {
          opacities.set(el, parseFloat(shownOpacity));
        }
        const inherited = getComputedStyle(el).color;
        const targets = [el, ...el.querySelectorAll("*")].filter(
          t => visible(t, opacities)
            && (t instanceof SVGSVGElement || (!(t instanceof SVGElement) && hasText(t))));
        for (const target of targets) {
          // A descendant uses the hover color only if it inherits the color.
          const own = getComputedStyle(target).color;
          const targetColor = fg && (target === el || own === inherited) ? fg : null;
          check(target, "hover " + part.trim(), targetColor, overrides, opacities);
        }
      }
    }
  }
  probe.remove();
  return JSON.stringify(results);
})
