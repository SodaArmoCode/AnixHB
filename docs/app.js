(() => {
  'use strict';

  const reduceMotion = window.matchMedia('(prefers-reduced-motion: reduce)');

  /* Screenshot switcher in the hero --------------------------------------- */

  const viewer = document.querySelector('[data-shots]');

  if (viewer) {
    const tabs = Array.from(viewer.querySelectorAll('[role="tab"]'));
    const slides = Array.from(viewer.querySelectorAll('.shots__slide'));
    const panel = viewer.querySelector('[role="tabpanel"]');
    const caption = viewer.querySelector('[data-caption-target]');
    const AUTO_MS = 5600;

    let index = 0;
    let timer = null;

    const select = (next) => {
      index = (next + tabs.length) % tabs.length;

      tabs.forEach((tab, i) => {
        const active = i === index;
        tab.setAttribute('aria-selected', String(active));
        tab.tabIndex = active ? 0 : -1;
      });

      slides.forEach((slide, i) => {
        const active = i === index;
        slide.classList.toggle('is-active', active);
        slide.setAttribute('aria-hidden', String(!active));
      });

      if (caption) caption.textContent = tabs[index].dataset.caption || '';
      if (panel) panel.setAttribute('aria-labelledby', tabs[index].id);
    };

    const stop = () => {
      if (timer !== null) {
        clearInterval(timer);
        timer = null;
      }
    };

    const start = () => {
      stop();
      if (reduceMotion.matches) return;
      timer = setInterval(() => select(index + 1), AUTO_MS);
    };

    tabs.forEach((tab, i) => {
      tab.tabIndex = i === 0 ? 0 : -1;

      tab.addEventListener('click', () => {
        select(i);
        stop();
      });

      tab.addEventListener('keydown', (event) => {
        let target = null;

        if (event.key === 'ArrowRight') target = i + 1;
        else if (event.key === 'ArrowLeft') target = i - 1;
        else if (event.key === 'Home') target = 0;
        else if (event.key === 'End') target = tabs.length - 1;

        if (target === null) return;

        event.preventDefault();
        const nextTab = tabs[(target + tabs.length) % tabs.length];
        nextTab.focus();
        select(tabs.indexOf(nextTab));
      });
    });

    viewer.addEventListener('mouseenter', stop);
    viewer.addEventListener('mouseleave', start);
    viewer.addEventListener('focusin', stop);
    viewer.addEventListener('focusout', (event) => {
      if (!viewer.contains(event.relatedTarget)) start();
    });
    document.addEventListener('visibilitychange', () => {
      if (document.hidden) stop();
      else start();
    });

    select(0);
    start();
  }

  /* Reveal sections on scroll --------------------------------------------- */

  const revealItems = Array.from(document.querySelectorAll('[data-reveal]'));

  if (revealItems.length) {
    if ('IntersectionObserver' in window && !reduceMotion.matches) {
      const observer = new IntersectionObserver(
        (entries) => {
          entries.forEach((entry) => {
            if (!entry.isIntersecting) return;
            entry.target.classList.add('is-in');
            observer.unobserve(entry.target);
          });
        },
        { rootMargin: '0px 0px -8% 0px', threshold: 0.08 },
      );

      revealItems.forEach((item) => observer.observe(item));
    } else {
      revealItems.forEach((item) => item.classList.add('is-in'));
    }
  }

  /* Copy build commands ---------------------------------------------------- */

  document.querySelectorAll('[data-copy]').forEach((button) => {
    button.addEventListener('click', async () => {
      const block = button.closest('.code');
      const source = block ? block.querySelector('code') : null;
      if (!source) return;

      const text = source.innerText.replace(/\n{3,}/g, '\n\n').trim();
      let copied = false;

      try {
        await navigator.clipboard.writeText(text);
        copied = true;
      } catch (error) {
        const area = document.createElement('textarea');
        area.value = text;
        area.setAttribute('readonly', '');
        area.style.position = 'fixed';
        area.style.opacity = '0';
        document.body.appendChild(area);
        area.select();
        copied = document.execCommand('copy');
        area.remove();
      }

      if (!copied) return;

      const label = button.textContent;
      button.textContent = 'Скопировано';
      window.setTimeout(() => {
        button.textContent = label;
      }, 1800);
    });
  });

  /* Changelog: release notes pulled from GitHub ----------------------------- */

  const changelog = document.querySelector('[data-changelog]');

  if (changelog) {
    const repo = changelog.dataset.repo || 'SodaArmoCode/AnixHB';
    const rail = changelog.querySelector('[data-changelog-list]');
    const panel = changelog.querySelector('[data-changelog-panel]');
    const releasesUrl = `https://github.com/${repo}/releases`;
    const cacheKey = `anixhb-releases:${repo}`;
    const cacheTtl = 10 * 60 * 1000;

    const longDate = new Intl.DateTimeFormat('ru-RU', { day: 'numeric', month: 'long', year: 'numeric' });
    const shortDate = new Intl.DateTimeFormat('ru-RU', { day: 'numeric', month: 'short', year: 'numeric' });

    const externalIcon = '<svg class="btn__icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M7 17 17 7"/><path d="M9 7h8v8"/></svg>';
    const downloadIcon = '<svg class="btn__icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M12 4v11"/><path d="m7.5 10.5 4.5 4.5 4.5-4.5"/><path d="M5 20h14"/></svg>';

    let releases = [];
    let activeIndex = 0;

    const el = (tag, className, text) => {
      const node = document.createElement(tag);
      if (className) node.className = className;
      if (text !== undefined && text !== null) node.textContent = text;
      return node;
    };

    const formatDate = (formatter, value) => {
      const date = new Date(value);
      if (Number.isNaN(date.getTime())) return '';
      return formatter.format(date).replace(/\s*г\.$/, '');
    };

    const plural = (count, one, few, many) => {
      const mod10 = count % 10;
      const mod100 = count % 100;
      if (mod10 === 1 && mod100 !== 11) return one;
      if (mod10 >= 2 && mod10 <= 4 && (mod100 < 12 || mod100 > 14)) return few;
      return many;
    };

    const changesLabel = (body) => {
      const count = String(body || '')
        .split(/\r?\n/)
        .filter((line) => /^\s*[-*+]\s+\S/.test(line)).length;

      if (!count) return '';
      return `${count} ${plural(count, 'пункт', 'пункта', 'пунктов')}`;
    };

    /* Release bodies are Markdown: escape first, then turn the supported
       marks into a small safe subset of HTML. */

    const escapeHtml = (value) => value.replace(/[&<>"']/g, (char) => ({
      '&': '&amp;',
      '<': '&lt;',
      '>': '&gt;',
      '"': '&quot;',
      "'": '&#39;',
    }[char]));

    const renderInline = (text) => escapeHtml(text)
      .replace(/`([^`]+)`/g, '<code>$1</code>')
      .replace(/\*\*([^*]+)\*\*/g, '<strong>$1</strong>')
      .replace(/\[([^\]]+)\]\((https?:\/\/[^\s)]+)\)/g, '<a href="$2" target="_blank" rel="noopener">$1</a>');

    const renderMarkdown = (source) => {
      const lines = String(source || '').replace(/\r\n?/g, '\n').split('\n');
      const html = [];
      let paragraph = [];
      let list = null;
      let code = null;

      const flushParagraph = () => {
        if (!paragraph.length) return;
        html.push(`<p>${renderInline(paragraph.join(' '))}</p>`);
        paragraph = [];
      };

      const flushList = () => {
        if (!list) return;
        const items = list.items.map((item) => `<li>${renderInline(item)}</li>`).join('');
        html.push(`<${list.type}>${items}</${list.type}>`);
        list = null;
      };

      lines.forEach((raw) => {
        const line = raw.replace(/\s+$/, '');

        if (code) {
          if (/^\s*```/.test(line)) {
            html.push(`<pre><code>${escapeHtml(code.join('\n'))}</code></pre>`);
            code = null;
          } else {
            code.push(raw);
          }
          return;
        }

        if (/^\s*```/.test(line)) {
          flushParagraph();
          flushList();
          code = [];
          return;
        }

        if (!line.trim()) {
          flushParagraph();
          flushList();
          return;
        }

        const heading = line.match(/^(#{1,6})\s+(.*)$/);
        if (heading) {
          flushParagraph();
          flushList();
          const tag = heading[1].length <= 2 ? 'h4' : 'h5';
          html.push(`<${tag}>${renderInline(heading[2])}</${tag}>`);
          return;
        }

        if (/^\s*(?:-{3,}|\*{3,}|_{3,})\s*$/.test(line)) {
          flushParagraph();
          flushList();
          html.push('<hr>');
          return;
        }

        const bullet = line.match(/^\s*[-*+]\s+(.*)$/);
        const numbered = line.match(/^\s*\d+[.)]\s+(.*)$/);

        if (bullet || numbered) {
          flushParagraph();
          const type = bullet ? 'ul' : 'ol';

          if (!list || list.type !== type) {
            flushList();
            list = { type, items: [] };
          }

          list.items.push((bullet || numbered)[1]);
          return;
        }

        if (list && /^\s{2,}\S/.test(raw)) {
          list.items[list.items.length - 1] += ` ${line.trim()}`;
          return;
        }

        if (list) flushList();
        paragraph.push(line.trim());
      });

      flushParagraph();
      flushList();
      if (code) html.push(`<pre><code>${escapeHtml(code.join('\n'))}</code></pre>`);

      return html.join('');
    };

    const makeLink = (className, icon, label, href) => {
      const link = el('a', className);
      link.href = href;
      link.target = '_blank';
      link.rel = 'noopener';
      link.innerHTML = icon;
      link.append(document.createTextNode(label));
      return link;
    };

    const syncLatest = (release) => {
      if (!release || release.prerelease || !release.tag) return;

      document.querySelectorAll('[data-latest-version]').forEach((node) => {
        node.textContent = node.dataset.latestVersion === 'plain'
          ? release.tag.replace(/^v/i, '')
          : release.tag;
      });

      const asset = release.assets.find((item) => /\.nro$/i.test(item.name));
      if (!asset) return;

      document.querySelectorAll('[data-latest-download]').forEach((link) => {
        link.href = asset.url;
        link.setAttribute('download', asset.name);
        if (link.classList.contains('btn')) link.title = `${asset.name} · ${release.tag}`;
      });
    };

    const renderRail = () => {
      rail.replaceChildren();

      releases.forEach((release, index) => {
        const tab = el('button', 'release-tab');
        tab.type = 'button';
        tab.id = `release-tab-${index}`;
        tab.setAttribute('role', 'tab');
        tab.setAttribute('aria-controls', 'release-panel');
        tab.setAttribute('aria-selected', String(index === activeIndex));
        tab.tabIndex = index === activeIndex ? 0 : -1;

        const top = el('span', 'release-tab__top');
        top.append(el('span', 'release-tab__ver', release.tag || 'без тега'));

        if (index === 0) {
          top.append(el('span', 'release-tab__badge', release.prerelease ? 'пре-релиз' : 'последний'));
        }

        tab.append(top, el('span', 'release-tab__date', formatDate(shortDate, release.date)));

        tab.addEventListener('click', () => selectRelease(index, false));
        tab.addEventListener('keydown', (event) => {
          let target = null;

          if (event.key === 'ArrowDown' || event.key === 'ArrowRight') target = activeIndex + 1;
          else if (event.key === 'ArrowUp' || event.key === 'ArrowLeft') target = activeIndex - 1;
          else if (event.key === 'Home') target = 0;
          else if (event.key === 'End') target = releases.length - 1;

          if (target === null) return;

          event.preventDefault();
          selectRelease(target, true);
        });

        rail.append(tab);
      });
    };

    const renderRelease = () => {
      const release = releases[activeIndex];
      if (!release) return;

      const head = el('header', 'release__head');
      const info = el('div', 'release__info');
      const version = el('h3', 'release__ver', release.tag || 'без тега');

      if (activeIndex === 0) {
        version.append(el('span', 'release__badge', release.prerelease ? 'пре-релиз' : 'последний'));
      }

      info.append(version);

      const meta = [formatDate(longDate, release.date), changesLabel(release.body)].filter(Boolean).join(' · ');
      if (meta) info.append(el('p', 'release__date', meta));

      const actions = el('div', 'release__actions');
      actions.append(makeLink('btn btn--ghost btn--small', externalIcon, 'Открыть на GitHub', release.url));

      const asset = release.assets.find((item) => /\.nro$/i.test(item.name)) || release.assets[0];
      if (asset) {
        const download = makeLink('btn btn--primary btn--small', downloadIcon, `Скачать ${asset.name}`, asset.url);
        download.setAttribute('download', asset.name);
        actions.append(download);
      }

      head.append(info, actions);

      const notes = el('div', 'release__notes');
      notes.innerHTML = renderMarkdown(release.body) || '<p>Описание к этому релизу пока не заполнено.</p>';

      panel.replaceChildren(head, notes);
      panel.setAttribute('aria-labelledby', `release-tab-${activeIndex}`);
    };

    const selectRelease = (next, focusTab) => {
      if (!releases.length) return;

      activeIndex = (next + releases.length) % releases.length;

      rail.querySelectorAll('[role="tab"]').forEach((tab, index) => {
        const active = index === activeIndex;
        tab.setAttribute('aria-selected', String(active));
        tab.tabIndex = active ? 0 : -1;
        if (active && focusTab) tab.focus();
      });

      renderRelease();
    };

    const showSkeleton = () => {
      rail.replaceChildren();
      panel.removeAttribute('aria-labelledby');

      for (let i = 0; i < 3; i += 1) {
        const tab = el('div', 'skeleton skeleton--tab');
        tab.setAttribute('aria-hidden', 'true');
        rail.append(tab);
      }

      const state = el('p', 'changelog__state', 'Загружаем релизы…');
      state.setAttribute('role', 'status');

      const box = el('div', 'release-skeleton');
      box.setAttribute('aria-hidden', 'true');
      box.append(el('div', 'skeleton skeleton--title'));

      [94, 82, 88, 64].forEach((width) => {
        const line = el('div', 'skeleton skeleton--line');
        line.style.width = `${width}%`;
        box.append(line);
      });

      panel.replaceChildren(state, box);
    };

    const showFallback = (message) => {
      rail.replaceChildren();
      panel.removeAttribute('aria-labelledby');

      const box = el('div', 'changelog__fallback');
      const state = el('p', 'changelog__state', message);
      state.setAttribute('role', 'status');

      box.append(
        state,
        makeLink('btn btn--ghost btn--small', externalIcon, 'Открыть релизы на GitHub', releasesUrl),
      );
      panel.replaceChildren(box);
    };

    const readCache = () => {
      try {
        const raw = sessionStorage.getItem(cacheKey);
        if (!raw) return null;
        const parsed = JSON.parse(raw);
        return parsed && Array.isArray(parsed.data) ? parsed : null;
      } catch (error) {
        return null;
      }
    };

    const writeCache = (data) => {
      try {
        sessionStorage.setItem(cacheKey, JSON.stringify({ time: Date.now(), data }));
      } catch (error) {
        /* Storage may be unavailable; releases still render for this visit. */
      }
    };

    const normalize = (items) => items
      .filter((item) => item && item.tag_name && !item.draft)
      .map((item) => ({
        tag: item.tag_name,
        date: item.published_at || item.created_at || '',
        url: item.html_url || releasesUrl,
        body: item.body || '',
        prerelease: Boolean(item.prerelease),
        assets: (item.assets || [])
          .filter((asset) => asset && asset.browser_download_url)
          .map((asset) => ({ name: asset.name || 'asset', url: asset.browser_download_url })),
      }))
      .sort((a, b) => new Date(b.date) - new Date(a.date));

    const showLoaded = () => {
      renderRail();
      renderRelease();
      syncLatest(releases[0]);
    };

    const loadReleases = async () => {
      showSkeleton();

      const cached = readCache();
      if (cached && Date.now() - cached.time < cacheTtl && cached.data.length) {
        releases = cached.data;
        activeIndex = 0;
        showLoaded();
        return;
      }

      try {
        const response = await fetch(`https://api.github.com/repos/${repo}/releases?per_page=30`, {
          headers: { Accept: 'application/vnd.github+json' },
        });

        if (!response.ok) throw new Error(`GitHub API responded with ${response.status}`);

        const data = normalize(await response.json());
        if (!data.length) {
          showFallback('Релизов пока нет — первый появится позже.');
          return;
        }

        releases = data;
        activeIndex = 0;
        writeCache(data);
        showLoaded();
      } catch (error) {
        if (cached && cached.data.length) {
          releases = cached.data;
          activeIndex = 0;
          showLoaded();
          return;
        }

        showFallback('Не удалось загрузить историю обновлений. Проверьте соединение и попробуйте ещё раз.');
      }
    };

    loadReleases();
  }

  /* New Year theme -------------------------------------------------------- */

  const root = document.documentElement;
  const nyToggle = document.querySelector('[data-ny-toggle]');
  const themeMeta = document.querySelector('meta[name="theme-color"]');
  const THEME_KEY = 'anixhb-ny-theme';

  const snow = (() => {
    const canvas = document.querySelector('[data-snow]');
    if (!canvas) return { setActive() {} };

    const ctx = canvas.getContext('2d');
    let flakes = [];
    let frame = null;
    let width = 0;
    let height = 0;

    const makeFlake = (spread) => {
      const depth = Math.random();

      return {
        x: Math.random() * width,
        y: spread ? Math.random() * height : -12 - Math.random() * 50,
        r: 0.8 + depth * 2.1,
        speed: 0.35 + depth * 1.15,
        sway: 10 + depth * 18,
        phase: Math.random() * Math.PI * 2,
        wave: 0.0005 + Math.random() * 0.0008,
        alpha: 0.3 + depth * 0.55,
      };
    };

    const resize = () => {
      const dpr = Math.min(window.devicePixelRatio || 1, 2);
      width = window.innerWidth;
      height = window.innerHeight;
      canvas.width = Math.round(width * dpr);
      canvas.height = Math.round(height * dpr);
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

      const count = Math.max(26, Math.min(110, Math.round(width / 16)));
      flakes = Array.from({ length: count }, () => makeFlake(true));
    };

    const tick = (time) => {
      ctx.clearRect(0, 0, width, height);

      for (let i = 0; i < flakes.length; i += 1) {
        const flake = flakes[i];
        flake.y += flake.speed;

        if (flake.y > height + 12) {
          flakes[i] = makeFlake(false);
          continue;
        }

        const x = flake.x + Math.sin(flake.phase + time * flake.wave) * flake.sway;
        ctx.beginPath();
        ctx.fillStyle = `rgba(228, 241, 255, ${flake.alpha})`;
        ctx.arc(x, flake.y, flake.r, 0, Math.PI * 2);
        ctx.fill();
      }

      frame = window.requestAnimationFrame(tick);
    };

    const stop = () => {
      if (frame !== null) {
        window.cancelAnimationFrame(frame);
        frame = null;
      }

      ctx.clearRect(0, 0, width, height);
    };

    const start = () => {
      if (frame !== null) return;
      if (!root.classList.contains('theme-ny') || reduceMotion.matches || document.hidden) return;
      resize();
      frame = window.requestAnimationFrame(tick);
    };

    window.addEventListener('resize', () => {
      if (frame !== null) resize();
    });

    document.addEventListener('visibilitychange', () => {
      if (document.hidden) stop();
      else start();
    });

    const onMotionChange = () => {
      if (reduceMotion.matches) stop();
      else start();
    };

    if (typeof reduceMotion.addEventListener === 'function') {
      reduceMotion.addEventListener('change', onMotionChange);
    } else if (typeof reduceMotion.addListener === 'function') {
      reduceMotion.addListener(onMotionChange);
    }

    return {
      setActive(active) {
        if (active) start();
        else stop();
      },
    };
  })();

  const syncTheme = () => {
    const active = root.classList.contains('theme-ny');
    if (nyToggle) nyToggle.setAttribute('aria-pressed', String(active));
    if (themeMeta) themeMeta.setAttribute('content', active ? '#060a16' : '#08080a');
  };

  syncTheme();
  snow.setActive(root.classList.contains('theme-ny'));

  if (nyToggle) {
    nyToggle.addEventListener('click', () => {
      const active = root.classList.toggle('theme-ny');

      try {
        localStorage.setItem(THEME_KEY, active ? 'on' : 'off');
      } catch (error) {
        /* Storage may be blocked in private mode; the toggle still works for this visit. */
      }

      syncTheme();
      snow.setActive(active);
    });
  }

  /* Header border after scroll -------------------------------------------- */

  const header = document.querySelector('.site-header');

  if (header) {
    const onScroll = () => {
      header.classList.toggle('is-scrolled', window.scrollY > 8);
    };

    onScroll();
    window.addEventListener('scroll', onScroll, { passive: true });
  }
})();
