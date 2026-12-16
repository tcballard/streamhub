# Using StreamHub

StreamHub is a media launcher and YouTube player for Omarchy Linux. Install it once, then choose which services get a place in your launcher. Start with the app that matches what you want to do.

| Open | Use it for |
|---|---|
| **StreamHub** | Browse YouTube, continue watching, switch services, manage apps and choose account preferences. |
| **YouTube (StreamHub)** | Go straight to the native YouTube player. If you already have a browser shortcut named YouTube, this is a separate entry. |
| **BBC iPlayer** | Open the BBC site in its own window. The BBC handles search, sign-in, consent, availability and programme playback. |

The Hub and YouTube share a player and local watch history. Opening the other icon brings the existing app forward and changes the view. The web player starts on demand. Switching between published web providers closes the previous web page, so finish or pause what you are watching first.

## Watch a video

1. Open **YouTube (StreamHub)**. Choose a category or press **/** and type a search. Search covers YouTube. To find a BBC programme or a film on your server, use the search inside that service.
2. Choose a result and press **Enter** or tap it. Use **Space** to pause, **Left** and **Right** to seek five seconds, **J** and **L** to seek ten seconds, and **F** for fullscreen.
3. Press **S** for captions when available. Use `[` and `]` for speed. Click or tap the resolution to cycle through tracks. **Auto** uses the device profile and available formats. **F8** shows actual resolution, decoder and dropped frames.
4. Press **Esc** to go back. Pick an unfinished video from **Continue Watching** to resume it. Progress is saved on this device. Each web service manages its own watch history.

On TV, use the directional pad and Select. During native playback press **Down** to open controls. Go to **Quality**, highlight a resolution and press Select. Menu steps back. Home on a configured Omarchy TV remote returns to the dock. The remote can send text to a supported YouTube search field. Web controls vary by site.

The native player can select up to 1080p when offered. It selects tracks at startup and when you change quality. It does not continuously switch bitrate. A 1080p stream on a 720p display is scaled down. If playback stutters, try 720p or Auto.

## Choose your providers

Press **Ctrl+,** in the Hub for **Apps & accounts**. On a small screen choose **Apps**. On TV choose **+** in the sidebar.

| Provider | How it opens |
|---|---|
| YouTube | Native search, categories and playback. A web view is also available. |
| BBC iPlayer, ITVX, Twitch | The provider’s own website and controls. |
| Netflix, Prime Video, Disney+, Max, Apple TV+, Paramount+ | Web access. Some titles or services require an account, supported browser, DRM or regional availability. |
| Plex, Jellyfin | Web players for your own library. Jellyfin defaults to the local machine on port 8096. For another server use **Custom app**. |

Choose **Add app** to create an icon and show the service in the Hub. Choose **Hide app** to remove the icon while keeping settings and accounts. **Hide in hub** hides a sidebar entry. YouTube remains the Hub’s home view. There is no background launcher to leave running.

For a private server, choose **Custom app** or **Custom service**, give it a name and enter its web address. Use a stable address without passwords, tokens or temporary links. Sign in on the service itself. **Forget** removes the custom definition after confirmation. Sign out on the site to end a session.

## Accounts and privacy

Public YouTube browsing works without linking a browser. For account feeds, choose **YouTube login** and select a supported signed-in Chromium, Chrome or Firefox profile. StreamHub uses that browser’s YouTube session to request Home, Subscriptions and Watch Later. Choose **Off** to stop using it. SponsorBlock is optional in Control Center (**C**).

Published web apps use WPE WebKit. A Hub-only page on a supported desktop can use Qt WebEngine. Those browsers store sessions separately. After adding an icon, the provider may ask you to sign in again. A launcher gives you a shortcut to the site. The provider determines availability, licensing and playback support.

The phone, tablet and TV layouts run on compatible Omarchy Linux installations. The TV remote is a separate component for Omarchy TV. It is not a controller for stock tvOS.

## When a connection fails

- **“Can't connect securely”** means the app could not establish a secure connection. Older versions displayed **(6)** for this [Qt network error](https://doc.qt.io/qt-6/qnetworkreply.html#NetworkError-enum). Check your clock and whether the provider opens without a certificate warning on the current network. If needed, use a trusted network where the service is permitted. Keep certificate checks enabled. Choose **Retry** or press **Enter** when Retry is highlighted.
- **“Showing cached videos”** means the category is showing saved results. Thumbnails can remain visible while the network is unavailable. Select the category again to refresh it.
- **A temporary interruption** during Auto startup can trigger one recovery attempt. Press **Esc** or Menu to cancel. Changing the selected video also cancels the pending attempt.
- **An HTTP refusal or a sign-in prompt** leaves **Back** highlighted. Press Enter to return to the selected result, or choose **Retry** later. Check access with the service. Reinstalling cannot grant access to a restricted video.
- **Open in browser** opens the selected video’s official watch page in your default desktop browser. On TV, phone and tablet, **Open on YouTube** uses the bundled web player when installed. Press **Down** on the error card to reach it, then Select. Only the video ID goes into the watch URL. The browser uses its own session, and playback there depends on YouTube. On the XPS, signed-out playback in the embedded site sometimes stopped after about 40 seconds.

See the [provider guide](provider-apps.md) for installation, rollback and testing, and the [XPS validation report](xps-validation.md) for measured performance.
