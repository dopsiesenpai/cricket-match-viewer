# Cricket Match Viewer

A command-line cricket match viewer written in C. It fetches Cricbuzz match pages and extracts live and recent match information.

## Features

- Lists live and recent matches and supports text search for matches.
- Displays teams, match format, venue, status, scores, and available scorecard details.
- Refreshes a selected live match approximately every 30 seconds.
- Parses HTML and embedded JSON with libcurl and Jansson.

## Build

Requires a C compiler, libcurl, and Jansson. Install the development packages for both libraries before building.

```sh
cc -std=gnu11 cricketfinal.c -o cricket-viewer $(pkg-config --cflags --libs libcurl jansson)
```

## Run

```sh
./cricket-viewer
```

Choose whether to view the live/recent list or search for a match. Select a match to view its details. Live score updates depend on Cricbuzz page availability and structure.

The program displays fetched scores. It does not predict future scores.
