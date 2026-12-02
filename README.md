# ReliefNet - Disaster Relief Coordination

C++ backend (HTTP server + built-in database + supply allocation engine) with a Netflix-style,
fully responsive HTML/CSS/JavaScript front end. **No external libraries or installs needed.**

## Folder structure

```
ReliefNet/
├── backend/server.cpp     <- C++ server, REST API, database, allocation algorithm
├── public/login.html, login.js  <- sign in / register (User, Volunteer, Admin)
├── public/index.html      <- the app: tabs depend on your role + animated hero banner
├── public/style.css       <- Netflix theme, animations, responsive layout
├── public/app.js          <- front-end logic, calls the C++ API
├── public/img/*.svg       <- animated banners & card images (flood, wildfire, cyclone, ...)
├── data/reliefnet.db      <- the DATABASE (created automatically on first run)
└── .vscode/tasks.json     <- one-click build/run in VS Code
```

## Requirements

A C++17 compiler (g++).
- **Windows:** install MSYS2 MinGW-w64 (or WinLibs) and make sure `g++` works in the VS Code terminal.
- **macOS:** `xcode-select --install`
- **Linux:** `sudo apt install g++`

## Run it (VS Code)

1. Unzip, then open the **ReliefNet** folder in VS Code (File > Open Folder).
2. Open the terminal (Ctrl + `) and build:
   - Windows: `g++ -std=c++17 -O2 backend/server.cpp -o reliefnet.exe -lws2_32`
   - macOS / Linux: `g++ -std=c++17 -O2 backend/server.cpp -o reliefnet`
3. Start the server **from the ReliefNet folder**:
   - Windows: `.\reliefnet.exe`
   - macOS / Linux: `./reliefnet`
4. Open **http://localhost:8080** in your browser (works on a phone too if you change the bind address - see Notes).
If port 8080 is already occupied, use `.\reliefnet.exe --port 8081` on Windows or `./reliefnet --port 8081` on macOS/Linux, then open **http://localhost:8081**.

Shortcut: press **Ctrl+Shift+B** to build, or run the task **Run ReliefNet** (Terminal > Run Task).
Stop the server with Ctrl+C. Everything works offline (Google Fonts is optional; fallback fonts are used without internet).

## Sign-in, roles and the admin account

Open http://localhost:8080 - you are sent to the **login page** (`public/login.html`) and every page and API call
needs a valid session. Choose a tab - **User**, **Volunteer** or **Admin** - then sign in with email + password.
Users and volunteers can create their own account with **Create an account**; admin accounts cannot be self-registered.
Use **Try a demo account** on the login page to fill in any of the three demo sign-ins below.

| Role | Email | Password |
|---|---|---|
| **Admin** (special account) | `admin@reliefnet.com` | `Relief@Admin#2026` |
| Demo user | `user@reliefnet.com` | `User@12345` |
| Demo volunteer | `volunteer@reliefnet.com` | `Volunteer@123` |

(Rahul and Meera, the other demo volunteers, also use `Volunteer@123`.)
**Change the admin password** after the first login (the key button in the top bar), or edit `ADMIN_EMAIL` / `ADMIN_PASS`
at the top of `server.cpp` *before the first run* (or delete the `data` folder to re-create the database).

### What each role can do

| | User (seeks help) | Volunteer (shares resources) | Admin (monitors everything) |
|---|---|---|---|
| View alerts, areas, dashboard | yes | yes | yes |
| Ask for food / blankets / first-aid | yes (sees only own requests) | - | yes |
| Cancel a request | own pending ones | - | any |
| Share resources with the warehouse | - | yes (sees own contributions) | yes (sees all) |
| Volunteer directory + own status toggle | - | yes | yes (any volunteer) |
| See all supply requests, confirm pending deliveries, allocation results/history | - | yes | yes |
| Publish / delete alerts, add / remove areas | - | - | yes |
| Add stock, run allocation, reset demo data | - | - | yes |
| **Admin Console**: all accounts (disable / enable / delete), activity log of every login and action | - | - | yes |

All rules are enforced **on the server**, not just hidden in the page.
Volunteers can confirm direct delivery on pending requests; this marks the request fulfilled and updates delivered coverage without deducting warehouse stock.

### Security notes
- Passwords are never stored: each is salted and hashed (SHA-256, 20,000 rounds). Hashes never leave the server.
- Login sessions are random 256-bit tokens that expire after 12 hours of inactivity; **Logout** ends the session immediately.
  Restarting the server signs everyone out.
- 5 wrong passwords lock that email for 60 seconds. Disabled / deleted accounts lose access at once.
- This is a learning/demo project running on localhost over plain HTTP. For a real deployment put it behind HTTPS and
  use a standard password-hashing library (bcrypt / Argon2).

## The database

`data/reliefnet.db` is a persistent database file managed by the C++ server itself.
- Created automatically (with demo data and the admin account) the first time you run the server.
- Every change is saved immediately (atomic write: temp file, then swap). Data **survives restarts**.
- Tables: accounts, areas, alerts, requests, donations, inventory, allocation history, activity log.
- **Dashboard > Reset Demo Data** (admin) restores demo alerts/areas/requests/stock but keeps all accounts.
  Delete the `data` folder to start completely fresh.
- A database from the previous version is backed up as `reliefnet.db.old.bak` and replaced by a new one.

## Features

Animated SVG banners, floating particles, 3D card tilt, button ripple, scroll-reveal, count-up numbers, coverage rings,
toasts, confirm dialogs, search + filters, LIVE/OFFLINE indicator, auto-refresh every 15 s, fully responsive (phone to desktop).

## The C++ allocation feature (`allocateSupplies()` in server.cpp)

For each of Food, Blankets and First-Aid:
1. remaining need = need - already delivered, for every area
2. if the warehouse can cover everyone, everyone is fully served
3. otherwise stock is shared in proportion to (remaining need x severity)
4. leftover units go one-by-one to the most severe areas
5. inventory is reduced, areas are updated, request statuses become Partial / Fulfilled, the run is saved to history

Default sizing for a new area: 1 food pack per person, 1 blanket per 2 people, 1 first-aid kit per 10 people.

## REST API

Public: `POST /api/login`, `POST /api/register`, `GET /api/public/areas`, `GET /api/health`.
All others need the header `Authorization: Bearer <token>`:
`GET /api/me|alerts|areas|volunteers|requests|donations|inventory|dashboard|history|admin/users|admin/activity`
`POST /api/logout|password|alerts|areas|requests|donations|inventory|allocate|reset|volunteers/toggle`
`POST /api/{alerts|areas|requests}/delete`, `POST /api/admin/users/{toggle|delete}` with `{ "id": n }`

## Notes

- Port busy? Start the server with `--port 8081`; the front end automatically uses the server when opened on port 8081.
- The server listens on localhost only. To open it from another device, change `INADDR_LOOPBACK` to `INADDR_ANY` in `main()`.
- Opening `public/login.html` with VS Code Live Server also works; it talks to the C++ server on port 8080.
