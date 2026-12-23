namespace GridOverlay.YtMusicPlugin.Engine;

/// <summary>
/// Resilient JavaScript bridge injected into https://music.youtube.com.
/// Streams live playback metadata, queue tracks, sidebar playlists, and search results
/// to the C# plugin host via window.chrome.webview.postMessage.
/// </summary>
public static class YtMusicBridgeScript
{
    public const string Script = """
    (() => {
        if (window.__gridOverlayYtmInitialized) return;
        window.__gridOverlayYtmInitialized = true;

        const post = (payload) => {
            try {
                if (window.chrome && window.chrome.webview) {
                    window.chrome.webview.postMessage(JSON.stringify(payload));
                }
            } catch (_) {}
        };

        const upgradeThumb = (url) => {
            if (!url || typeof url !== 'string') return '';
            if (url.startsWith('data:')) return '';
            return url
                .replace(/=w\d+-h\d+/g, '=w544-h544')
                .replace(/=s\d+-/g, '=s544-');
        };

        const getVideo = () =>
            document.querySelector('video.html5-main-video') ||
            document.querySelector('video');

        const getPlayer = () =>
            document.querySelector('#movie_player') ||
            document.getElementById('movie_player');

        const textOf = (el) => (el && el.textContent ? el.textContent.trim() : '');

        const extractListId = (href) => {
            if (!href) return '';
            try {
                const u = new URL(href, window.location.origin);
                return u.searchParams.get('list') || '';
            } catch (_) {
                const m = href.match(/[?&]list=([^&]+)/);
                return m ? decodeURIComponent(m[1]) : '';
            }
        };

        const extractVideoId = (href) => {
            if (!href) return '';
            try {
                const u = new URL(href, window.location.origin);
                return u.searchParams.get('v') || '';
            } catch (_) {
                return '';
            }
        };

        const scrapePlaylists = () => {
            const seen = new Set();
            const list = [];
            const pushItem = (id, title, subtitle, url, thumb, badge) => {
                const cleanTitle = (title || '').trim();
                const key = id || url || cleanTitle;
                if (!key || !cleanTitle || seen.has(key)) return;
                seen.add(key);
                list.push({
                    id: id || '',
                    title: cleanTitle,
                    subtitle: (subtitle || '').trim(),
                    url: url || (id ? `https://music.youtube.com/playlist?list=${encodeURIComponent(id)}` : ''),
                    thumbnailUrl: upgradeThumb(thumb || ''),
                    isCustom: false,
                    isBuiltIn: id === 'LM',
                    badge: badge || (id === 'LM' ? 'liked' : 'playlist')
                });
            };

            // 1. Sidebar guide entries (available on almost every YT Music page)
            const guideEntries = document.querySelectorAll('ytmusic-guide-entry-renderer');
            for (const entry of guideEntries) {
                const titleEl = entry.querySelector('.title, yt-formatted-string.title');
                const subEl = entry.querySelector('.subtitle, yt-formatted-string.subtitle');
                const linkEl = entry.querySelector('a[href]');
                const title = textOf(titleEl);
                const sub = textOf(subEl);
                const href = linkEl ? linkEl.getAttribute('href') : '';
                const listId = extractListId(href);

                // Include Liked Music or any playlist entry in sidebar
                if (listId) {
                    const fullUrl = new URL(href, window.location.origin).href;
                    const img = entry.querySelector('img');
                    pushItem(listId, title, sub, fullUrl, img ? img.src : '', listId === 'LM' ? 'liked' : 'playlist');
                } else if (title && sub && /плейлист|playlist|автоплейлист|liked|понравивш/i.test(sub + ' ' + title)) {
                    // Some guide entries use Polymer click handlers without explicit href
                    const entryId = 'guide:' + title;
                    pushItem(entryId, title, sub, '', '', /liked|понравивш/i.test(title) ? 'liked' : 'playlist');
                }
            }

            // 2. Visible playlist cards (Home / Library / Explore)
            const cards = document.querySelectorAll('ytmusic-two-row-item-renderer');
            for (const card of cards) {
                if (list.length >= 40) break;
                const link = card.querySelector('a[href*="playlist?list="], a[href*="browse/VL"]');
                if (!link) continue;
                const href = link.getAttribute('href') || '';
                let listId = extractListId(href);
                if (!listId && href.includes('browse/VL')) {
                    listId = href.split('browse/VL')[1].split(/[/?#]/)[0];
                }
                if (!listId) continue;
                const title = textOf(card.querySelector('.title, yt-formatted-string.title')) || textOf(link);
                const sub = textOf(card.querySelector('.subtitle, yt-formatted-string.subtitle'));
                const img = card.querySelector('img');
                const fullUrl = `https://music.youtube.com/playlist?list=${encodeURIComponent(listId)}`;
                pushItem(listId, title, sub, fullUrl, img ? img.src : '', listId === 'LM' ? 'liked' : 'disc');
            }

            return list;
        };

        const scrapeQueue = () => {
            const items = [];
            const queueNodes = document.querySelectorAll('ytmusic-player-queue #contents ytmusic-player-queue-item');
            if (queueNodes.length > 0) {
                let idx = 0;
                for (const node of queueNodes) {
                    if (items.length >= 60) break;
                    const title = textOf(node.querySelector('.song-title, yt-formatted-string.song-title'));
                    if (!title) { idx++; continue; }
                    const artist = textOf(node.querySelector('.byline, yt-formatted-string.byline'));
                    const duration = textOf(node.querySelector('.duration, yt-formatted-string.duration'));
                    const img = node.querySelector('img');
                    const isSelected = node.hasAttribute('selected') || node.getAttribute('aria-selected') === 'true';
                    items.push({
                        index: idx,
                        title,
                        artist,
                        duration,
                        thumbnailUrl: img ? img.src : '',
                        isSelected,
                        source: 'queue',
                        browseType: 'song',
                        href: ''
                    });
                    idx++;
                }
                return items;
            }

            // Fallback: tracks visible on current playlist/album page
            const rowNodes = document.querySelectorAll('ytmusic-playlist-shelf-renderer ytmusic-responsive-list-item-renderer, ytmusic-shelf-renderer ytmusic-responsive-list-item-renderer');
            let rowIdx = 0;
            for (const row of rowNodes) {
                if (items.length >= 50) break;
                const titleEl = row.querySelector('.title-column yt-formatted-string.title, .title yt-formatted-string, a.yt-simple-endpoint');
                const title = textOf(titleEl);
                if (!title) { rowIdx++; continue; }
                const subEl = row.querySelector('.secondary-flex-columns yt-formatted-string, .secondary-flex-columns');
                const artist = textOf(subEl).replace(/\s+/g, ' ').trim();
                const durEl = row.querySelector('.fixed-columns yt-formatted-string');
                const duration = textOf(durEl);
                const img = row.querySelector('img');
                const link = row.querySelector('a[href]');
                items.push({
                    index: rowIdx,
                    title,
                    artist,
                    duration,
                    thumbnailUrl: img ? img.src : '',
                    isSelected: false,
                    source: 'page',
                    browseType: 'song',
                    href: link ? new URL(link.getAttribute('href'), window.location.origin).href : ''
                });
                rowIdx++;
            }

            return items;
        };

        const scrapeSearchResults = () => {
            const results = [];
            if (!window.location.pathname.startsWith('/search')) return results;

            const rows = document.querySelectorAll('ytmusic-search-page ytmusic-responsive-list-item-renderer');
            let idx = 0;
            for (const row of rows) {
                if (results.length >= 20) break;
                const titleEl = row.querySelector('.title-column yt-formatted-string.title, .title yt-formatted-string');
                const title = textOf(titleEl);
                if (!title) { idx++; continue; }

                const subEl = row.querySelector('.secondary-flex-columns');
                const subtitle = textOf(subEl).replace(/\s+/g, ' ').trim();
                const img = row.querySelector('img');
                const link = row.querySelector('a[href]');
                const href = link ? new URL(link.getAttribute('href'), window.location.origin).href : '';
                const isPlaylist = /playlist\?list=|browse\/VL/i.test(href) || /плейлист|playlist|альбом|album/i.test(subtitle);

                results.push({
                    index: idx,
                    title,
                    artist: subtitle,
                    duration: '',
                    thumbnailUrl: img ? img.src : '',
                    isSelected: false,
                    source: 'search',
                    browseType: isPlaylist ? 'playlist' : 'song',
                    href
                });
                idx++;
            }
            return results;
        };

        const collectState = () => {
            const video = getVideo();
            const player = getPlayer();
            const bar = document.querySelector('ytmusic-player-bar');
            const ms = navigator.mediaSession && navigator.mediaSession.metadata ? navigator.mediaSession.metadata : null;

            let title = textOf(bar && bar.querySelector('.title.ytmusic-player-bar, yt-formatted-string.title'));
            if (!title && ms && ms.title) title = ms.title;

            let byline = textOf(bar && bar.querySelector('.byline.ytmusic-player-bar, yt-formatted-string.byline'));
            let artist = '';
            let album = '';
            if (byline) {
                const parts = byline.split('•').map(p => p.trim()).filter(Boolean);
                artist = parts[0] || byline;
                album = parts[1] || '';
            } else if (ms) {
                artist = ms.artist || '';
                album = ms.album || '';
            }

            let artworkUrl = '';
            const barImg = bar && bar.querySelector('img.image, .thumbnail-image-wrapper img');
            if (barImg && barImg.src) artworkUrl = barImg.src;
            if (!artworkUrl && ms && Array.isArray(ms.artwork) && ms.artwork.length > 0) {
                artworkUrl = ms.artwork[ms.artwork.length - 1].src || '';
            }
            artworkUrl = upgradeThumb(artworkUrl);

            let isPlaying = false;
            if (video) {
                isPlaying = !video.paused && !video.ended && video.readyState >= 2;
            } else if (bar) {
                const playBtn = bar.querySelector('#play-pause-button');
                const label = (playBtn && (playBtn.getAttribute('title') || playBtn.getAttribute('aria-label') || '')) || '';
                isPlaying = /pause|пауза|приостановить/i.test(label);
            }

            let currentTime = 0;
            let duration = 0;
            if (player && typeof player.getCurrentTime === 'function' && typeof player.getDuration === 'function') {
                try {
                    const pt = player.getCurrentTime();
                    const pd = player.getDuration();
                    if (Number.isFinite(pt) && pt >= 0) currentTime = pt;
                    if (Number.isFinite(pd) && pd > 0) duration = pd;
                } catch (_) {}
            }
            if (duration <= 0 && video) {
                if (Number.isFinite(video.currentTime) && video.currentTime >= 0) currentTime = video.currentTime;
                if (Number.isFinite(video.duration) && video.duration > 0) duration = video.duration;
            }

            let volume = 80;
            let isMuted = false;
            if (player && typeof player.getVolume === 'function') {
                try {
                    const pv = player.getVolume();
                    if (Number.isFinite(pv)) volume = Math.max(0, Math.min(100, Math.round(pv)));
                    isMuted = typeof player.isMuted === 'function' ? !!player.isMuted() : (video ? !!video.muted : false);
                } catch (_) {}
            } else {
                const volSlider = bar && bar.querySelector('#volume-slider');
                if (volSlider && Number.isFinite(Number(volSlider.value))) {
                    volume = Math.max(0, Math.min(100, Math.round(Number(volSlider.value))));
                    isMuted = video ? !!video.muted : (volume === 0);
                } else if (video) {
                    volume = Number.isFinite(video.volume) ? Math.round(video.volume * 100) : 80;
                    isMuted = !!video.muted;
                }
            }

            const likeRenderer = bar && bar.querySelector('#like-button-renderer');
            const likeStatus = (likeRenderer && likeRenderer.getAttribute('like-status')) || 'INDIFFERENT';

            let repeatMode = (bar && bar.getAttribute('repeat-mode')) || 'NONE';
            if (!repeatMode || repeatMode === 'NONE') {
                const repeatBtn = bar && bar.querySelector('.repeat');
                const rLabel = (repeatBtn && (repeatBtn.getAttribute('aria-label') || repeatBtn.getAttribute('title') || '')) || '';
                if (/one|один|1/i.test(rLabel)) repeatMode = 'ONE';
                else if (/all|все|повтор включ/i.test(rLabel)) repeatMode = 'ALL';
            }

            const shuffleBtn = bar && bar.querySelector('.shuffle');
            const isShuffle = !!(shuffleBtn && (shuffleBtn.getAttribute('aria-pressed') === 'true' || shuffleBtn.classList.contains('active')));

            const signInLink = document.querySelector('a.sign-in-link, ytmusic-nav-bar a[href*="ServiceLogin"]');
            const avatarImg = document.querySelector('ytmusic-settings-button img, #avatar-btn img');
            const isSignedIn = !!avatarImg || !signInLink;

            return {
                type: 'state',
                title: title || '',
                artist: artist || '',
                album: album || '',
                artworkUrl,
                isPlaying,
                currentTime,
                duration,
                volume,
                isMuted,
                likeStatus,
                repeatMode,
                isShuffle,
                isSignedIn,
                currentUrl: window.location.href,
                playlistId: extractListId(window.location.href),
                videoId: extractVideoId(window.location.href),
                queue: scrapeQueue(),
                playlists: scrapePlaylists(),
                searchResults: scrapeSearchResults()
            };
        };

        let lastPayloadHash = '';
        const emitState = (force = false) => {
            const state = collectState();
            const hash = JSON.stringify([
                state.title, state.artist, state.artworkUrl, state.isPlaying,
                Math.floor(state.currentTime), Math.floor(state.duration),
                state.volume, state.isMuted, state.likeStatus, state.repeatMode,
                state.isSignedIn, state.queue.length, state.playlists.length, state.searchResults.length,
                state.queue.findIndex(q => q.isSelected)
            ]);
            if (force || hash !== lastPayloadHash) {
                lastPayloadHash = hash;
                post(state);
            }
        };

        const bindVideoEvents = () => {
            const v = getVideo();
            if (!v || v.__gridOverlayBound) return;
            v.__gridOverlayBound = true;
            ['play', 'pause', 'ended', 'volumechange', 'loadedmetadata', 'seeked'].forEach(ev => {
                v.addEventListener(ev, () => emitState(true), { passive: true });
            });
        };

        // Helper: find and click play button on a playlist page after navigation
        let pendingAutoPlayTimer = null;
        const schedulePlaylistAutoPlay = (shuffle) => {
            if (pendingAutoPlayTimer) {
                clearInterval(pendingAutoPlayTimer);
                pendingAutoPlayTimer = null;
            }
            let attempts = 0;
            pendingAutoPlayTimer = setInterval(() => {
                attempts++;
                if (attempts > 36) {
                    clearInterval(pendingAutoPlayTimer);
                    pendingAutoPlayTimer = null;
                    return;
                }

                // If we are on a watch page, ensure video plays
                if (window.location.pathname.startsWith('/watch')) {
                    const v = getVideo();
                    if (v) {
                        if (v.paused) v.play().catch(() => {});
                        clearInterval(pendingAutoPlayTimer);
                        pendingAutoPlayTimer = null;
                        setTimeout(() => emitState(true), 400);
                    }
                    return;
                }

                // Look for playlist header buttons
                const header = document.querySelector('ytmusic-responsive-header-renderer, ytmusic-detail-header-renderer, ytmusic-editable-playlist-detail-header-renderer');
                if (header) {
                    if (shuffle) {
                        const buttons = header.querySelectorAll('button, yt-button-renderer');
                        for (const b of buttons) {
                            const txt = ((b.textContent || '') + ' ' + (b.getAttribute('aria-label') || '')).toLowerCase();
                            if (txt.includes('перемеш') || txt.includes('shuffle')) {
                                b.click();
                                clearInterval(pendingAutoPlayTimer);
                                pendingAutoPlayTimer = null;
                                setTimeout(() => emitState(true), 600);
                                return;
                            }
                        }
                    }

                    const playBtn =
                        header.querySelector('ytmusic-play-button-renderer button') ||
                        header.querySelector('ytmusic-play-button-renderer') ||
                        header.querySelector('button[aria-label*="Воспроизвести"], button[aria-label*="Play"]');
                    if (playBtn) {
                        playBtn.click();
                        clearInterval(pendingAutoPlayTimer);
                        pendingAutoPlayTimer = null;
                        setTimeout(() => emitState(true), 600);
                        return;
                    }
                }

                // Fallback: click first track play button in playlist shelf
                const firstTrackPlay = document.querySelector(
                    'ytmusic-playlist-shelf-renderer ytmusic-responsive-list-item-renderer ytmusic-play-button-renderer, ' +
                    'ytmusic-shelf-renderer ytmusic-responsive-list-item-renderer ytmusic-play-button-renderer'
                );
                if (firstTrackPlay) {
                    firstTrackPlay.click();
                    clearInterval(pendingAutoPlayTimer);
                    pendingAutoPlayTimer = null;
                    setTimeout(() => emitState(true), 600);
                }
            }, 350);
        };

        window.__gridOverlayYtm = {
            emitNow: () => emitState(true),

            playPause: () => {
                const btn = document.querySelector('ytmusic-player-bar #play-pause-button');
                if (btn) {
                    btn.click();
                } else {
                    const v = getVideo();
                    if (v) {
                        if (v.paused) v.play().catch(() => {});
                        else v.pause();
                    }
                }
                setTimeout(() => emitState(true), 180);
            },

            next: () => {
                const btn = document.querySelector('ytmusic-player-bar .next-button');
                if (btn) btn.click();
                setTimeout(() => emitState(true), 250);
            },

            prev: () => {
                const btn = document.querySelector('ytmusic-player-bar .previous-button');
                if (btn) btn.click();
                setTimeout(() => emitState(true), 250);
            },

            seek: (seconds) => {
                if (!Number.isFinite(seconds)) return;
                const player = getPlayer();
                const v = getVideo();
                let dur = 0;
                if (player && typeof player.getDuration === 'function') {
                    try {
                        const pd = player.getDuration();
                        if (Number.isFinite(pd) && pd > 0) dur = pd;
                    } catch (_) {}
                }
                if (dur <= 0 && v && Number.isFinite(v.duration) && v.duration > 0) {
                    dur = v.duration;
                }
                if (dur <= 0) return;

                const target = Math.max(0, Math.min(seconds, Math.max(0, dur - 0.5)));
                let sought = false;
                if (player && typeof player.seekTo === 'function') {
                    try {
                        player.seekTo(target, true);
                        sought = true;
                    } catch (_) {}
                }
                if (!sought && v) {
                    v.currentTime = target;
                }
                const prog = document.querySelector('ytmusic-player-bar #progress-bar');
                if (prog) {
                    try { prog.value = Math.round(target); } catch (_) {}
                }
                setTimeout(() => emitState(true), 140);
            },

            setVolume: (vol) => {
                if (!Number.isFinite(vol)) return;
                const clamped = Math.max(0, Math.min(100, Math.round(vol)));
                const player = getPlayer();
                const v = getVideo();
                let appliedViaPlayer = false;

                if (player && typeof player.setVolume === 'function') {
                    try {
                        if (clamped === 0) {
                            player.setVolume(0);
                            if (typeof player.mute === 'function') player.mute();
                        } else {
                            if (typeof player.isMuted === 'function' && player.isMuted() && typeof player.unMute === 'function') {
                                player.unMute();
                            }
                            player.setVolume(clamped);
                        }
                        appliedViaPlayer = true;
                    } catch (_) {}
                }

                if (!appliedViaPlayer && v) {
                    v.muted = clamped === 0;
                    v.volume = clamped / 100;
                }

                const slider = document.querySelector('ytmusic-player-bar #volume-slider');
                if (slider) {
                    try {
                        slider.value = clamped;
                        if ('immediateValue' in slider) slider.immediateValue = clamped;
                        if (!appliedViaPlayer) {
                            slider.dispatchEvent(new Event('change', { bubbles: true }));
                            slider.dispatchEvent(new CustomEvent('immediate-value-changed', { detail: { value: clamped }, bubbles: true }));
                            slider.dispatchEvent(new CustomEvent('value-changed', { detail: { value: clamped }, bubbles: true }));
                        }
                    } catch (_) {}
                }
                setTimeout(() => emitState(true), 100);
            },

            toggleMute: () => {
                const player = getPlayer();
                const btn = document.querySelector('ytmusic-player-bar .volume');
                if (btn) {
                    btn.click();
                } else if (player && typeof player.isMuted === 'function') {
                    try {
                        if (player.isMuted()) player.unMute();
                        else player.mute();
                    } catch (_) {}
                } else {
                    const v = getVideo();
                    if (v) v.muted = !v.muted;
                }
                setTimeout(() => emitState(true), 120);
            },

            toggleLike: () => {
                const btn = document.querySelector('ytmusic-player-bar #like-button-renderer .like button, ytmusic-player-bar #like-button-renderer .like');
                if (btn) btn.click();
                setTimeout(() => emitState(true), 220);
            },

            toggleDislike: () => {
                const btn = document.querySelector('ytmusic-player-bar #like-button-renderer .dislike button, ytmusic-player-bar #like-button-renderer .dislike');
                if (btn) btn.click();
                setTimeout(() => emitState(true), 220);
            },

            toggleShuffle: () => {
                const btn = document.querySelector('ytmusic-player-bar .shuffle');
                if (btn) btn.click();
                setTimeout(() => emitState(true), 220);
            },

            cycleRepeat: () => {
                const btn = document.querySelector('ytmusic-player-bar .repeat');
                if (btn) btn.click();
                setTimeout(() => emitState(true), 220);
            },

            playQueueItem: (index, source) => {
                if (source === 'page') {
                    const rows = document.querySelectorAll('ytmusic-playlist-shelf-renderer ytmusic-responsive-list-item-renderer, ytmusic-shelf-renderer ytmusic-responsive-list-item-renderer');
                    const row = rows[index];
                    if (row) {
                        const play = row.querySelector('ytmusic-play-button-renderer, .thumbnail-overlay, a.yt-simple-endpoint');
                        if (play) play.click();
                        else row.click();
                    }
                } else {
                    const items = document.querySelectorAll('ytmusic-player-queue #contents ytmusic-player-queue-item');
                    const item = items[index];
                    if (item) {
                        const play = item.querySelector('ytmusic-play-button-renderer, .left-items, .thumbnail-overlay');
                        if (play) play.click();
                        else item.click();
                    }
                }
                setTimeout(() => emitState(true), 350);
            },

            playPlaylistByGuideTitle: (title, shuffle) => {
                const entries = document.querySelectorAll('ytmusic-guide-entry-renderer');
                for (const entry of entries) {
                    const t = textOf(entry.querySelector('.title, yt-formatted-string.title'));
                    if (t.toLowerCase() === (title || '').toLowerCase()) {
                        const target = entry.querySelector('tp-yt-paper-item, a') || entry;
                        target.click();
                        schedulePlaylistAutoPlay(!!shuffle);
                        return true;
                    }
                }
                return false;
            },

            openAndPlayUrl: (url, shuffle) => {
                if (!url) return;
                if (window.location.href === url) {
                    schedulePlaylistAutoPlay(!!shuffle);
                } else {
                    sessionStorage.setItem('__gridOverlayPendingAutoPlay', shuffle ? 'shuffle' : 'play');
                    window.location.href = url;
                }
            },

            search: (query) => {
                if (!query) return;
                window.location.href = `https://music.youtube.com/search?q=${encodeURIComponent(query)}`;
            },

            playSearchResult: (index) => {
                const rows = document.querySelectorAll('ytmusic-search-page ytmusic-responsive-list-item-renderer');
                const row = rows[index];
                if (!row) return;
                const play = row.querySelector('ytmusic-play-button-renderer');
                if (play) {
                    play.click();
                } else {
                    const link = row.querySelector('a[href]');
                    if (link) {
                        sessionStorage.setItem('__gridOverlayPendingAutoPlay', 'play');
                        link.click();
                    }
                }
                setTimeout(() => emitState(true), 450);
            },

            openLibraryPlaylists: () => {
                if (!window.location.pathname.startsWith('/library/playlists')) {
                    window.location.href = 'https://music.youtube.com/library/playlists';
                } else {
                    emitState(true);
                }
            }
        };

        // Resume pending autoplay after full navigation to playlist URL
        const pending = sessionStorage.getItem('__gridOverlayPendingAutoPlay');
        if (pending) {
            sessionStorage.removeItem('__gridOverlayPendingAutoPlay');
            schedulePlaylistAutoPlay(pending === 'shuffle');
        }

        // Main polling loop (500ms) + video event hooks
        setInterval(() => {
            bindVideoEvents();
            emitState(false);
        }, 500);

        setTimeout(() => {
            bindVideoEvents();
            emitState(true);
        }, 900);
    })();
    """;
}
