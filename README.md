# slayarr railgun

<p align="center">
  <img src="docs/railgun.webp" width="100%" alt="You tap a game on your phone at home. The signal reaches the railgun at Grandpa's house, and the railgun beams the game to his TV. No remote needed.">
</p>

A small board you plug in at someone else's house. It finds their TVs, and those join your list in
[slayarr](https://slayarr.com). You tap their TV, and what you picked starts playing. They don't
touch a thing.

The TV fetches the video itself, straight from your slayarr server. The board only finds the TVs and
works them: play, pause, seek, volume, stop.

**It's early.** It works, and we're still testing it.

## What you'll need

- A [slayarr](https://github.com/criticalvideo/slayarr) server that can be reached over `https` from that house
- One of these boards, a USB-C cable that carries data, and a USB charger
- [PlatformIO](https://platformio.org/install/cli) on a computer, to put the program on the board once

| Board | Build | How it's doing |
|---|---|---|
| ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM) | `esp32s3` | The one we've used most. |
| Seeed Studio XIAO ESP32C6 | `xiao-c6` | New. Casts to an AirPlay TV. After some restarts its Wi-Fi drops out for up to a minute or so. |

Both use 2.4 GHz Wi-Fi.

## Put the program on it

    git clone https://github.com/criticalvideo/slayarr-railgun
    cd slayarr-railgun
    pio run -e esp32s3 -t upload      # or: -e xiao-c6

With several boards plugged in, add `--upload-port <port>`; `pio device list` shows them.

If the upload can't connect, put the board in download mode: hold BOOT, tap RESET, release BOOT,
upload, then tap RESET alone. If the computer doesn't see the board at all, the cable is probably
charge-only.

## Set it up from a phone

1. In slayarr, open **Settings › Your server › Railguns › Add a railgun**. Name the house, tap
   **Make its link**, and copy the link.
2. Plug the board in at that house. Within a minute it has its own Wi-Fi, named `railgun-` and four
   characters.
3. Join that Wi-Fi on your phone. A page opens by itself (if not, it's at `http://192.168.4.1`). Pick
   the house's Wi-Fi, type its password, paste the link.

The page says when it has joined the Wi-Fi and reached your server, or why it couldn't. A minute after
it worked, the board's own Wi-Fi closes. The TVs show up in slayarr as `Living Room TV (Mom's)`.

The board keeps up to 10 Wi-Fi networks and joins the strongest one in range, so it can move from house
to house. To change its Wi-Fi or server later, use **Open its set-up page** in slayarr's list of
railguns. You can rename and restart it there too.

That set-up Wi-Fi is open. While it's up, anyone near enough could point the board at another server. The
page never shows a saved password or key.

## Which TVs

- **Chromecast** and TVs with it built in.
- **AirPlay** on other makers' TVs, such as Roku, Vizio, LG and Samsung. Tried on a Hisense Roku and a
  Vizio.
- **Not yet:** Apple TVs and Macs (they show in the list but won't play), and Roku's own way of casting.

## Updates

A minute after starting, and every 6 hours after that, with no TV on, the board looks for a newer
program at slayarr.com. **That includes a board you built yourself:** when we release a higher version,
it replaces yours. If you're changing the code, type `update off` in the console.

- Each kind of chip has its own updates, and a board refuses one made for another chip.
- A new program is on trial for 5 minutes. If it can't reach your server, or crashes first, the board
  goes back to the old one.
- Updates come over https and are checked for damage, but they aren't signed.

To serve your own: raise `VERSION` in `src/main.cpp`, run `./release.py https://your.site/folder`, put
what it writes in `release/` at that address, and give each board its file with
`update https://your.site/folder/firmware.json` (for the XIAO, `.../folder/esp32c6/firmware.json`).

## The console

`pio device monitor` opens it. `help` lists everything.

    wifi <name> <password>        add a network and join it (wifi alone lists them)
    server <address> <key>        the slayarr server to take orders from
    name <text>                   what this house is called in slayarr
    scan                          find the TVs, numbered
    cast 1 <url>                  play a URL on number 1, a Chromecast (mp4, or .m3u8 for HLS)
    air 2 <url> [start]           the same on an AirPlay TV (HLS), from that many seconds
    pause / play / seek 120 / vol 0.3 / stop / status
    log                           show every message and every call to the server
    pair <n|ip[:port]>            pair with an AirPlay TV; nothing shows on it
    update                        look for a newer program now (update off: never)
    setup                         open the board's own Wi-Fi and set-up page for 10 minutes
    tls <host>                    would the board trust it as a server?

Opening the USB port from a script can restart the board.

## How it works

The board is behind that house's router, so your server can't call it. It calls the server instead
(`POST /cast/helper`), and the server holds the call open until there's an order. The other end is
[`cast/helper.py`](https://github.com/criticalvideo/slayarr/blob/master/cast/helper.py) in slayarr.

| | |
|---|---|
| `src/main.cpp` | Wi-Fi, finding TVs, the calls to the server, updates, set-up and the console |
| `src/setup_page.h` | The set-up page |
| `src/link.cpp` | Reads the link slayarr makes for a board |
| `src/nets.cpp` | The Wi-Fi networks it knows |
| `src/cast.cpp` | Chromecast: TLS to port 8009, protobuf and JSON |
| `src/airplay.cpp` | AirPlay 2: a video on the TV's play queue |
| `src/hap.cpp`, `src/srp_group.h` | AirPlay's pairing |
| `src/chachapoly.cpp` | ChaCha20-Poly1305, which the board's mbedTLS is built without |
| `src/bplist.cpp` | Apple's binary plists, which AirPlay messages are in |
| `src/player.h` | What a Chromecast and an AirPlay TV have in common |

The server's certificate is checked for its name and who issued it. Its dates aren't: the board has no
clock.

## Tests

These run on a computer, with no board:

    python3 test/bplist_test.py
    python3 test/link_test.py
    python3 test/nets_test.py
    python3 test/chachapoly_test.py       # needs a clone of slayarr in the folder next to this one
    python3 test/setup_page.py            # the set-up page in a browser, with a pretend board

## License

[AGPL-3.0](LICENSE), the same as slayarr.
