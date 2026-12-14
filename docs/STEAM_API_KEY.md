# Getting a Steam Web API key (for Workshop browsing)

Mural browses the Workshop with Steam's official Web API, which needs a free key tied to your account.

1. Open <https://steamcommunity.com/dev/apikey> and sign in (Mural app → Settings → **Get a key…** opens it).
2. **Domain Name:** type anything, e.g. `localhost`. It isn't checked.
3. Tick the terms box and click **Register**.
4. Copy the 32-character key shown under **Key**.
5. Mural app → **Settings** → paste it → **Save**. The Browse tab loads straight away.

Requirements Steam enforces:
- Steam Guard must be enabled on the account.
- The account must have spent at least $5 (buying Wallpaper Engine covers this).

Notes:
- The key is stored only in `~/.config/mural/mural.conf` and is only sent to `api.steampowered.com`.
- Browsing never subscribes to anything. **Subscribe in Steam** opens the item in the Steam client, where you click Subscribe. Steam downloads it in the background (Wallpaper Engine must be installed in Steam) and Mural picks it up automatically.
- If you ever leak the key, revoke it on the same page and make a new one.
