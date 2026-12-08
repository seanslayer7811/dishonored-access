// Walkable paths on the game's navigation mesh. Included by world.inl.
//
// Every Pylon actor in the level holds a UNavigationMeshBase (Pylon.NavMeshPtr). Its native layout was read from the
// running game (the main menu scene has a small pylon):
//   +38  TArray Verts   stride 28, position (FVector) at +0
//   +98  TArray Polys   stride found at runtime (every poly starts with its owning mesh pointer)
//          poly +08 TArray<WORD> PolyVerts, +20 PolyCenter, +38 PolyNormal
//   +150 FMatrix LocalToWorld
// The mod copies all polys into its own graph on a background thread and joins polys whose edges overlap, inside a
// pylon and across pylons, so it needs none of the engine's own edge data. Paths are A* over polys, then pulled
// tight with the funnel algorithm, keeping 40 cm off corners.
enum : DWORD { NM_VERTS = 0x38, NM_POLYS = 0x98, NM_L2W = 0x150, NV_STRIDE = 0x28, NP_VERTS = 0x08, NP_CENTER = 0x20, NP_NORMAL = 0x38 };

// A link to a neighbouring poly. `jump`: not walkable, a climb up (1) or a drop down (2) from `a` (on this poly's
// edge) to `b` (on the other); the mesh has no such links of its own, so they are made from edges that come close.
struct NavPortal { int to; Vec a, b; char jump = 0; };
struct NavPoly { std::vector<Vec> pts; Vec c, n; float minx, miny, maxx, maxy, minz, maxz; std::vector<NavPortal> links; };
struct NavWall { Vec a, b; int poly = -1; };  // a stretch of mesh edge that joins nothing: a wall, a drop or a ledge
struct NavData {
    std::vector<NavPoly> polys;
    std::unordered_map<long long, std::vector<int>> grid;   // 2D cells of 512 cm -> polys
    std::vector<NavWall> walls;
    std::unordered_map<long long, std::vector<int>> wallGrid;   // 2D cells of 256 cm -> walls
    int links = 0;
};
static const float NAV_CELL = 512, WALL_CELL = 256;
static long long CellKey(int x, int y) { return ((long long)x << 32) ^ (unsigned)y; }

static std::mutex navLock;
static std::shared_ptr<NavData> nav;              // current graph, swapped in when a build finishes
static std::vector<DWORD> navMeshes, navSeen;     // meshes the graph was built from / found in the last scan
static volatile LONG navBuilding;

// Reads one mesh into polys. Runs on the build thread; reads are guarded, and the mesh data does not change once
// its level is loaded.
static bool ReadMesh(DWORD m, std::vector<NavPoly>& out) {
    DWORD vd = U32(m + NM_VERTS), vn = U32(m + NM_VERTS + 4), pd = U32(m + NM_POLYS), pn = U32(m + NM_POLYS + 4);
    if (!vd || !pd || !vn || !pn || vn > 200000 || pn > 200000) return false;
    DWORD stride = 0;
    if (pn == 1) stride = 0xA0;
    for (DWORD s = 0x9C; !stride && s <= 0x200; s += 4)
        if (U32(pd + s) == m && (pn < 3 || U32(pd + 2 * s) == m)) stride = s;
    if (!stride) { Log("Navmesh " + Hex(m) + ": poly size not found"); return false; }
    float mx[16];
    if (!Rd(m + NM_L2W, mx, sizeof(mx))) return false;
    std::vector<Vec> verts(vn);
    for (DWORD i = 0; i < vn; i++) {
        Vec l = VecAt(vd + i * NV_STRIDE);
        verts[i].x = l.x * mx[0] + l.y * mx[4] + l.z * mx[8] + mx[12];
        verts[i].y = l.x * mx[1] + l.y * mx[5] + l.z * mx[9] + mx[13];
        verts[i].z = l.x * mx[2] + l.y * mx[6] + l.z * mx[10] + mx[14];
    }
    for (DWORD i = 0; i < pn; i++) {
        DWORD poly = pd + i * stride;
        if (U32(poly) != m) continue;
        DWORD id = U32(poly + NP_VERTS), in = U32(poly + NP_VERTS + 4);
        if (!id || in < 3 || in > 64) continue;
        WORD idx[64];
        if (!Rd(id, idx, in * 2)) continue;
        NavPoly p;
        bool bad = false;
        for (DWORD k = 0; k < in; k++) { if (idx[k] >= vn) { bad = true; break; } p.pts.push_back(verts[idx[k]]); }
        if (bad) continue;
        p.minx = p.miny = p.minz = 1e30f; p.maxx = p.maxy = p.maxz = -1e30f;
        Vec c;
        for (const Vec& v : p.pts) {
            p.minx = (std::min)(p.minx, v.x); p.maxx = (std::max)(p.maxx, v.x); p.miny = (std::min)(p.miny, v.y);
            p.maxy = (std::max)(p.maxy, v.y); p.minz = (std::min)(p.minz, v.z); p.maxz = (std::max)(p.maxz, v.z);
            c.x += v.x; c.y += v.y; c.z += v.z;
        }
        c.x /= p.pts.size(); c.y /= p.pts.size(); c.z /= p.pts.size();
        p.c = c;
        // Normal from the polygon itself (Newell), so a rotated mesh still works.
        Vec nrm;
        for (size_t k = 0; k < p.pts.size(); k++) {
            const Vec& a = p.pts[k]; const Vec& b = p.pts[(k + 1) % p.pts.size()];
            nrm.x += (a.y - b.y) * (a.z + b.z); nrm.y += (a.z - b.z) * (a.x + b.x); nrm.z += (a.x - b.x) * (a.y + b.y);
        }
        float l = sqrtf(nrm.x * nrm.x + nrm.y * nrm.y + nrm.z * nrm.z);
        if (l > 0) { nrm.x /= l; nrm.y /= l; nrm.z /= l; }
        if (nrm.z < 0) { nrm.x = -nrm.x; nrm.y = -nrm.y; nrm.z = -nrm.z; }
        p.n = nrm;
        out.push_back(std::move(p));
    }
    return true;
}
static bool SafeReadMesh(DWORD m, std::vector<NavPoly>& out) {
    __try { return ReadMesh(m, out); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Joins polys whose edges lie on each other (shared edges, T-junctions and pylon seams alike).
static void LinkPolys(NavData& d) {
    struct Edge { int poly; Vec a, b; };
    std::vector<Edge> edges;
    for (int i = 0; i < (int)d.polys.size(); i++) {
        auto& pts = d.polys[i].pts;
        for (size_t k = 0; k < pts.size(); k++) edges.push_back({ i, pts[k], pts[(k + 1) % pts.size()] });
    }
    const float EC = 256;
    std::unordered_map<long long, std::vector<int>> eg;
    for (int e = 0; e < (int)edges.size(); e++) {
        const Edge& E = edges[e];
        int x0 = (int)floorf((std::min)(E.a.x, E.b.x) / EC), x1 = (int)floorf((std::max)(E.a.x, E.b.x) / EC);
        int y0 = (int)floorf((std::min)(E.a.y, E.b.y) / EC), y1 = (int)floorf((std::max)(E.a.y, E.b.y) / EC);
        if ((x1 - x0 + 1) * (y1 - y0 + 1) > 400) continue;
        for (int x = x0; x <= x1; x++) for (int y = y0; y <= y1; y++) eg[CellKey(x, y)].push_back(e);
    }
    std::set<std::pair<int, int>> done;
    // How much of each edge is shared with a neighbour, as parameter ranges along it; the rest is wall.
    std::vector<std::vector<std::pair<float, float>>> cover(edges.size());
    auto paramOn = [&](const Edge& E, const Vec& p) {
        float dx = E.b.x - E.a.x, dy = E.b.y - E.a.y, l2 = dx * dx + dy * dy;
        return l2 > 0 ? ((p.x - E.a.x) * dx + (p.y - E.a.y) * dy) / l2 : 0.0f;
    };
    for (auto& cell : eg) {
        auto& list = cell.second;
        for (size_t i = 0; i < list.size(); i++) for (size_t j = i + 1; j < list.size(); j++) {
            const Edge& A = edges[list[i]]; const Edge& B = edges[list[j]];
            if (A.poly == B.poly) continue;
            auto key = std::make_pair((std::min)(A.poly, B.poly), (std::max)(A.poly, B.poly));
            float dx = A.b.x - A.a.x, dy = A.b.y - A.a.y, dz = A.b.z - A.a.z;
            float len2 = dx * dx + dy * dy + dz * dz;
            if (len2 < 100) continue;
            // B's ends projected on A's line: both must lie on it (within 8 cm sideways, 30 cm in height).
            float t[2]; bool on = true;
            const Vec* be[2] = { &B.a, &B.b };
            for (int k = 0; k < 2; k++) {
                float px = be[k]->x - A.a.x, py = be[k]->y - A.a.y, pz = be[k]->z - A.a.z;
                t[k] = (px * dx + py * dy + pz * dz) / len2;
                float cx = A.a.x + dx * t[k] - be[k]->x, cy = A.a.y + dy * t[k] - be[k]->y, cz = A.a.z + dz * t[k] - be[k]->z;
                if (cx * cx + cy * cy > 64 || fabsf(cz) > 30) { on = false; break; }
            }
            if (!on) continue;
            float lo = (std::max)(0.0f, (std::min)(t[0], t[1])), hi = (std::min)(1.0f, (std::max)(t[0], t[1]));
            if ((hi - lo) * sqrtf(len2) < 30) continue;   // overlap shorter than 30 cm: just touching corners
            Vec pa{ A.a.x + dx * lo, A.a.y + dy * lo, A.a.z + dz * lo }, pb{ A.a.x + dx * hi, A.a.y + dy * hi, A.a.z + dz * hi };
            cover[list[i]].push_back({ lo, hi });
            float u0 = paramOn(B, pa), u1 = paramOn(B, pb);
            cover[list[j]].push_back({ (std::min)(u0, u1), (std::max)(u0, u1) });
            if (done.count(key)) continue;    // a second shared edge of the same pair: cover it, link once
            d.polys[A.poly].links.push_back({ B.poly, pa, pb });
            d.polys[B.poly].links.push_back({ A.poly, pa, pb });
            done.insert(key);
            d.links++;
        }
    }
    // Walls: the uncovered parts of every edge, at least 20 cm long.
    for (size_t e = 0; e < edges.size(); e++) {
        auto& cv = cover[e];
        std::sort(cv.begin(), cv.end());
        const Edge& E = edges[e];
        float len = sqrtf((E.b.x - E.a.x) * (E.b.x - E.a.x) + (E.b.y - E.a.y) * (E.b.y - E.a.y));
        if (len < 1) continue;
        float t = 0;
        auto emit = [&](float t0, float t1) {
            if ((t1 - t0) * len < 20) return;
            Vec a{ E.a.x + (E.b.x - E.a.x) * t0, E.a.y + (E.b.y - E.a.y) * t0, E.a.z + (E.b.z - E.a.z) * t0 };
            Vec b{ E.a.x + (E.b.x - E.a.x) * t1, E.a.y + (E.b.y - E.a.y) * t1, E.a.z + (E.b.z - E.a.z) * t1 };
            d.walls.push_back({ a, b, E.poly });
        };
        for (auto& c : cv) { float lo = (std::max)(0.0f, c.first), hi = (std::min)(1.0f, c.second); if (lo > t) emit(t, lo); t = (std::max)(t, hi); }
        if (t < 1) emit(t, 1);
    }
    for (int w = 0; w < (int)d.walls.size(); w++) {
        const NavWall& W = d.walls[w];
        int x0 = (int)floorf((std::min)(W.a.x, W.b.x) / WALL_CELL), x1 = (int)floorf((std::max)(W.a.x, W.b.x) / WALL_CELL);
        int y0 = (int)floorf((std::min)(W.a.y, W.b.y) / WALL_CELL), y1 = (int)floorf((std::max)(W.a.y, W.b.y) / WALL_CELL);
        if ((x1 - x0 + 1) * (y1 - y0 + 1) > 400) continue;
        for (int x = x0; x <= x1; x++) for (int y = y0; y <= y1; y++) d.wallGrid[CellKey(x, y)].push_back(w);
    }
}
// The push away from walls near a point standing at `at` (pawn height): for each wall within `reach` cm at about
// this floor's height, a push straight out from it, stronger the closer. Zero when clear.
static Vec WallPush(const NavData& d, const Vec& at, float reach) {
    Vec push;
    float floorZ = at.z - 88;
    int cx = (int)floorf(at.x / WALL_CELL), cy = (int)floorf(at.y / WALL_CELL);
    std::set<int> seen;
    for (int x = cx - 1; x <= cx + 1; x++) for (int y = cy - 1; y <= cy + 1; y++) {
        auto g = d.wallGrid.find(CellKey(x, y));
        if (g == d.wallGrid.end()) continue;
        for (int w : g->second) {
            if (!seen.insert(w).second) continue;
            const NavWall& W = d.walls[w];
            float dx = W.b.x - W.a.x, dy = W.b.y - W.a.y, l2 = dx * dx + dy * dy;
            float t = l2 > 0 ? (std::max)(0.0f, (std::min)(1.0f, ((at.x - W.a.x) * dx + (at.y - W.a.y) * dy) / l2)) : 0;
            Vec q{ W.a.x + dx * t, W.a.y + dy * t, W.a.z + (W.b.z - W.a.z) * t };
            if (fabsf(q.z - floorZ) > 120) continue;           // a wall of another floor
            float ox = at.x - q.x, oy = at.y - q.y, dist = sqrtf(ox * ox + oy * oy);
            if (dist >= reach || dist < 1) continue;
            float k = (reach - dist) / reach;
            push.x += ox / dist * k; push.y += oy / dist * k;
        }
    }
    return push;
}
// Climb and drop links between floors whose edges come within 1.3 m of each other across a height step: up to
// 2.5 m up (jump and mantle), or 0.4 to 6 m down (step off). Every sample along each wall edge is tried against the
// walls nearby; the closest pair per two polys becomes one link each way it can be taken. Some may run through a
// thin wall: those fail when tried, and the walk marks them so (NavFailJump) and plans around.
static float PolyZ(const NavPoly& p, float x, float y);
static int BuildJumps(NavData& d) {
    struct Best { float score; Vec a, b; };
    std::map<std::pair<int, int>, Best> best;      // (from, to) -> takeoff and landing
    std::set<std::pair<int, int>> linked;
    for (int i = 0; i < (int)d.polys.size(); i++) for (auto& l : d.polys[i].links) linked.insert({ i, l.to });
    for (const NavWall& W : d.walls) {
        float len = Dist2D(W.a, W.b);
        int n = (std::min)(10, (std::max)(1, (int)(len / 60)));
        for (int s = 0; s <= n; s++) {
            float f = n ? (float)s / n : 0.5f;
            Vec m{ W.a.x + (W.b.x - W.a.x) * f, W.a.y + (W.b.y - W.a.y) * f, W.a.z + (W.b.z - W.a.z) * f };
            int cx = (int)floorf(m.x / WALL_CELL), cy = (int)floorf(m.y / WALL_CELL);
            for (int x = cx - 1; x <= cx + 1; x++) for (int y = cy - 1; y <= cy + 1; y++) {
                auto g = d.wallGrid.find(CellKey(x, y));
                if (g == d.wallGrid.end()) continue;
                for (int w2 : g->second) {
                    const NavWall& V = d.walls[w2];
                    if (V.poly == W.poly || V.poly < 0 || W.poly < 0 || linked.count({ W.poly, V.poly })) continue;
                    float dx = V.b.x - V.a.x, dy = V.b.y - V.a.y, l2 = dx * dx + dy * dy;
                    float t = l2 > 0 ? (std::max)(0.0f, (std::min)(1.0f, ((m.x - V.a.x) * dx + (m.y - V.a.y) * dy) / l2)) : 0;
                    Vec q{ V.a.x + dx * t, V.a.y + dy * t, V.a.z + (V.b.z - V.a.z) * t };
                    float gap = Dist2D(m, q), dz = q.z - m.z;
                    if (gap > 130 || fabsf(dz) < 40 || dz > 250 || dz < -600) continue;
                    float score = gap + fabsf(dz) * 0.5f;
                    auto key = std::make_pair(W.poly, V.poly);
                    auto it = best.find(key);
                    if (it == best.end() || score < it->second.score) best[key] = { score, m, q };
                }
            }
        }
    }
    int n = 0;
    for (auto& b : best) {
        int from = b.first.first, to = b.first.second;
        Vec a = b.second.a, q = b.second.b;
        // Take off a little inside this floor and land a little inside the other.
        auto inward = [&](Vec p, int poly, float by) {
            const Vec& c = d.polys[poly].c;
            float dx = c.x - p.x, dy = c.y - p.y, l = sqrtf(dx * dx + dy * dy);
            if (l > 1) { float k = (std::min)(by, l) / l; p.x += dx * k; p.y += dy * k; p.z = PolyZ(d.polys[poly], p.x, p.y); }
            return p;
        };
        a = inward(a, from, 30); q = inward(q, to, 50);
        NavPortal l; l.to = to; l.a = a; l.b = q; l.jump = q.z > a.z ? 1 : 2;
        d.polys[from].links.push_back(l);
        n++;
    }
    return n;
}
// Links found not to work in play (a "climb" through a wall), and spots that block the way (a door locked for
// good). Paths avoid both until the level changes.
static std::mutex navBlockLock;
static std::set<std::pair<int, int>> failedJumps;
static std::vector<Vec> blockedSpots;
static void NavFailJump(int from, int to) { std::lock_guard<std::mutex> g(navBlockLock); failedJumps.insert({ from, to }); }
static void NavBlockSpot(const Vec& at) { std::lock_guard<std::mutex> g(navBlockLock); blockedSpots.push_back(at); }
static bool NavSpotBlocked(const Vec& at) {
    std::lock_guard<std::mutex> g(navBlockLock);
    for (const Vec& b : blockedSpots) if (Dist2D(b, at) < 150 && fabsf(b.z - at.z) < 250) return true;
    return false;
}
static Vec NavWallPush(const Vec& at, float reach) {
    std::shared_ptr<NavData> d;
    { std::lock_guard<std::mutex> g(navLock); d = nav; }
    return d ? WallPush(*d, at, reach) : Vec();
}

static DWORD WINAPI NavBuilder(void* arg) {
    std::vector<DWORD>* meshes = (std::vector<DWORD>*)arg;
    DWORD t0 = GetTickCount();
    auto d = std::make_shared<NavData>();
    int readOk = 0;
    for (DWORD m : *meshes) if (SafeReadMesh(m, d->polys)) readOk++;
    LinkPolys(*d);
    int jumps = BuildJumps(*d);
    Log("Navmesh: " + std::to_string(jumps) + " climb and drop links");
    for (int i = 0; i < (int)d->polys.size(); i++) {
        const NavPoly& p = d->polys[i];
        int x0 = (int)floorf(p.minx / NAV_CELL), x1 = (int)floorf(p.maxx / NAV_CELL);
        int y0 = (int)floorf(p.miny / NAV_CELL), y1 = (int)floorf(p.maxy / NAV_CELL);
        for (int x = x0; x <= x1; x++) for (int y = y0; y <= y1; y++) d->grid[CellKey(x, y)].push_back(i);
    }
    Log("Navmesh built: " + std::to_string(readOk) + "/" + std::to_string(meshes->size()) + " meshes, " +
        std::to_string(d->polys.size()) + " polys, " + std::to_string(d->links) + " links, " + std::to_string(d->walls.size()) + " wall edges, " +
        std::to_string(GetTickCount() - t0) + " ms");
    { std::lock_guard<std::mutex> g(navLock); nav = d; }
    { std::lock_guard<std::mutex> g(navBlockLock); failedJumps.clear(); }   // poly numbers changed
    delete meshes;
    InterlockedExchange(&navBuilding, 0);
    return 0;
}
// Called by the level scan with every pylon's mesh; rebuilds the graph when the set of meshes changes.
static void NavSeen(DWORD mesh) { if (mesh) navSeen.push_back(mesh); }
static void NavScanDone() {
    std::sort(navSeen.begin(), navSeen.end());
    navSeen.erase(std::unique(navSeen.begin(), navSeen.end()), navSeen.end());
    if (navSeen != navMeshes && !navBuilding) {
        navMeshes = navSeen;
        InterlockedExchange(&navBuilding, 1);
        CloseHandle(CreateThread(nullptr, 0, NavBuilder, new std::vector<DWORD>(navMeshes), 0, nullptr));
    }
    navSeen.clear();
}
static void NavReset() {
    { std::lock_guard<std::mutex> g(navLock); nav.reset(); navMeshes.clear(); navSeen.clear(); }
    std::lock_guard<std::mutex> g(navBlockLock); failedJumps.clear(); blockedSpots.clear();
}

// ---------- queries ----------
static float PolyZ(const NavPoly& p, float x, float y) {
    if (fabsf(p.n.z) < 0.05f) return p.c.z;
    return p.c.z - (p.n.x * (x - p.c.x) + p.n.y * (y - p.c.y)) / p.n.z;
}
static bool InPoly(const NavPoly& p, float x, float y) {
    bool in = false;
    for (size_t i = 0, j = p.pts.size() - 1; i < p.pts.size(); j = i++) {
        const Vec& a = p.pts[i]; const Vec& b = p.pts[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}
// The point of a poly closest to (x, y), on its floor: (x, y) itself when inside, else the nearest edge point moved
// 30 cm in toward the middle.
static Vec ClosestOnPoly(const NavPoly& p, float x, float y) {
    if (InPoly(p, x, y)) return { x, y, PolyZ(p, x, y) };
    Vec best; float bestD = 1e30f;
    for (size_t i = 0; i < p.pts.size(); i++) {
        const Vec& a = p.pts[i]; const Vec& b = p.pts[(i + 1) % p.pts.size()];
        float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
        float t = l2 > 0 ? (std::max)(0.0f, (std::min)(1.0f, ((x - a.x) * dx + (y - a.y) * dy) / l2)) : 0;
        Vec q{ a.x + dx * t, a.y + dy * t, a.z + (b.z - a.z) * t };
        float d = (q.x - x) * (q.x - x) + (q.y - y) * (q.y - y);
        if (d < bestD) { bestD = d; best = q; }
    }
    float cx = p.c.x - best.x, cy = p.c.y - best.y, cl = sqrtf(cx * cx + cy * cy);
    if (cl > 1) { float f = (std::min)(30.0f, cl / 2) / cl; best.x += cx * f; best.y += cy * f; best.z = PolyZ(p, best.x, best.y); }
    return best;
}
// The walkable floor nearest a point anywhere within about 25 meters, scoring height differences one and a half
// times (a marker in the air or under water belongs to the floor beside it, not one far above or below).
static int NearestPoly(const NavData& d, const Vec& at, Vec* onFloor) {
    int best = -1; float bestD = 2500.0f * 2500.0f;
    int cx = (int)floorf(at.x / NAV_CELL), cy = (int)floorf(at.y / NAV_CELL);
    for (int r = 0; r <= 5; r++) {
        for (int x = cx - r; x <= cx + r; x++) for (int y = cy - r; y <= cy + r; y++) {
            if (abs(x - cx) != r && abs(y - cy) != r) continue;          // this ring only
            auto g = d.grid.find(CellKey(x, y));
            if (g == d.grid.end()) continue;
            for (int i : g->second) {
                const NavPoly& p = d.polys[i];
                Vec q = ClosestOnPoly(p, at.x, at.y);
                float dz = (at.z - 88 - q.z) * 1.5f;
                float dd = (q.x - at.x) * (q.x - at.x) + (q.y - at.y) * (q.y - at.y) + dz * dz;
                if (dd < bestD) { bestD = dd; best = i; if (onFloor) *onFloor = q; }
            }
        }
        if (best >= 0 && sqrtf(bestD) < (r - 1) * NAV_CELL) break;          // nothing in a further ring can be closer
    }
    return best;
}

// The poly under a point (the floor below a standing pawn: up to 3.5 m below, 0.6 m above), else the nearest
// walkable floor within about 25 meters.
static int FindPoly(const NavData& d, const Vec& at) {
    int best = -1; float bestDz = 1e30f;
    int cx = (int)floorf(at.x / NAV_CELL), cy = (int)floorf(at.y / NAV_CELL);
    auto it = d.grid.find(CellKey(cx, cy));
    if (it != d.grid.end()) for (int i : it->second) {
        const NavPoly& p = d.polys[i];
        if (at.x < p.minx || at.x > p.maxx || at.y < p.miny || at.y > p.maxy || !InPoly(p, at.x, at.y)) continue;
        float dz = at.z - PolyZ(p, at.x, at.y);
        if (dz < -60 || dz > 350) continue;
        if (dz < bestDz) { bestDz = dz; best = i; }
    }
    if (best >= 0) return best;
    return NearestPoly(d, at, nullptr);
}
// Whether walkable floor is right under a standing pawn (not just somewhere near): false up on crates, pipes or the
// top of a cell, where the mesh doesn't go.
static bool NavUnderfoot(const Vec& at) {
    std::shared_ptr<NavData> d;
    { std::lock_guard<std::mutex> g(navLock); d = nav; }
    if (!d || d->polys.empty()) return true;            // no mesh at all: nothing to compare with
    int cx = (int)floorf(at.x / NAV_CELL), cy = (int)floorf(at.y / NAV_CELL);
    auto it = d->grid.find(CellKey(cx, cy));
    if (it == d->grid.end()) return false;
    for (int i : it->second) {
        const NavPoly& p = d->polys[i];
        if (at.x < p.minx - 60 || at.x > p.maxx + 60 || at.y < p.miny - 60 || at.y > p.maxy + 60) continue;
        Vec q = ClosestOnPoly(p, at.x, at.y);
        float dz = at.z - q.z;
        if (Dist2D(q, at) < 60 && dz > -60 && dz < 200) return true;
    }
    return false;
}

static float Cross2(const Vec& a, const Vec& b, const Vec& c) { return (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y); }
static bool Same2(const Vec& a, const Vec& b) { return fabsf(a.x - b.x) < 0.5f && fabsf(a.y - b.y) < 0.5f; }

// One mark per path point: how that point is reached (0 walking, 1 climbing up to it, 2 dropping down to it), and
// for a climb or drop the two polys it joins (so a failed one can be marked).
struct PathMark { char jump = 0; int from = -1, to = -1; };
// A path of points from `from` to `to` along the floor, with climbs and drops where the floors don't join. False
// when either end is off the mesh. When no way reaches the goal, the path goes to the reachable floor closest to it
// and `partial` is set. `extra`, when given, adds a cost for passing through a point (keeping a takedown out of
// enemies' sight). The path ends on the walkable floor nearest the goal: at the goal itself when it stands on the
// floor, else beside it (a marker up on a ledge, under water or in the air).
static bool NavPath(const Vec& from, const Vec& toIn, std::vector<Vec>& path, std::string& why, float (*extra)(const Vec&) = nullptr,
                    std::vector<PathMark>* marks = nullptr, bool* partial = nullptr) {
    std::shared_ptr<NavData> d;
    { std::lock_guard<std::mutex> g(navLock); d = nav; }
    if (partial) *partial = false;
    if (!d || d->polys.empty()) { why = "no navmesh"; return false; }
    int s = FindPoly(*d, from), e = FindPoly(*d, toIn);
    if (s < 0 || e < 0) { why = s < 0 ? "start off mesh" : "goal off mesh"; return false; }
    std::set<std::pair<int, int>> failed; std::vector<Vec> blocked;
    { std::lock_guard<std::mutex> g(navBlockLock); failed = failedJumps; blocked = blockedSpots; }
    auto spotBlocked = [&](const Vec& at) {
        for (const Vec& b : blocked) if (Dist2D(b, at) < 150 && fabsf(b.z - at.z) < 250) return true;
        return false;
    };
    auto standOn = [&](int poly, const Vec& want) {
        const NavPoly& ep = d->polys[poly];
        float dz = want.z - PolyZ(ep, want.x, want.y);
        if (InPoly(ep, want.x, want.y) && dz >= -60 && dz <= 350) return want;
        Vec v = ClosestOnPoly(ep, want.x, want.y);
        v.z += 88;                             // standing height, like the pawn's own location
        return v;
    };
    Vec to = standOn(e, toIn);
    // A* over polys; a poly's cost point is where it was entered (portal middle, or the landing of a climb or drop).
    struct Node { float g = 1e30f; int from = -1, via = -1; Vec at; bool closed = false; };
    std::unordered_map<int, Node> nodes;
    typedef std::pair<float, int> QE;
    std::vector<QE> open;
    auto h = [&](const Vec& v) { return Dist3D(v, to); };
    nodes[s].g = 0; nodes[s].at = from;
    open.push_back({ h(from), s });
    int expanded = 0, jumpsUsable = 0;
    while (!open.empty() && expanded < 60000) {
        std::pop_heap(open.begin(), open.end(), std::greater<QE>());
        int cur = open.back().second; open.pop_back();
        Node& cn = nodes[cur];
        if (cn.closed) continue;
        cn.closed = true; expanded++;
        if (cur == e) break;
        const NavPoly& p = d->polys[cur];
        for (int li = 0; li < (int)p.links.size(); li++) {
            const NavPortal& l = p.links[li];
            Vec mid = l.jump ? l.b : Vec{ (l.a.x + l.b.x) / 2, (l.a.y + l.b.y) / 2, (l.a.z + l.b.z) / 2 };
            if (l.jump && failed.count({ cur, l.to })) continue;
            if (!l.jump && spotBlocked(mid)) continue;        // through a door locked for good
            if (l.jump) jumpsUsable++;
            float climb = (std::max)(0.0f, mid.z - cn.at.z);
            // Walking is always preferred: a climb costs as much as 8 m of walking, a drop 4 m.
            float g = cn.g + Dist3D(cn.at, mid) + climb + (l.jump == 1 ? 800.0f : l.jump == 2 ? 400.0f : 0.0f);
            if (extra) g += extra(mid);
            Node& nn = nodes[l.to];
            if (nn.closed || g >= nn.g) continue;
            nn.g = g; nn.from = cur; nn.via = li; nn.at = mid;
            open.push_back({ g + h(mid), l.to }); std::push_heap(open.begin(), open.end(), std::greater<QE>());
        }
    }
    if (!nodes[e].closed) {
        // No way there: go as close as the reachable floor gets.
        int bestN = s; float bestD = 1e30f;
        for (auto& n : nodes) {
            if (!n.second.closed) continue;
            Vec c = ClosestOnPoly(d->polys[n.first], toIn.x, toIn.y);
            float dd = Dist3D({ c.x, c.y, c.z + 88 }, toIn);
            if (dd < bestD) { bestD = dd; bestN = n.first; }
        }
        why = "no way to the goal (" + std::to_string(expanded) + " polys reachable)";
        if (partial) *partial = true;
        e = bestN;
        to = standOn(e, toIn);
    }
    std::vector<int> chain;
    for (int c = e; c != s; c = nodes[c].from) chain.push_back(c);
    std::reverse(chain.begin(), chain.end());

    path.clear(); path.push_back(from);
    if (marks) { marks->clear(); marks->push_back(PathMark()); }
    // Funnel (string pulling) over one walkable stretch: Mikko Mononen's simple stupid funnel, left = Cross2 > 0.
    auto funnel = [&](const Vec& start, std::vector<Vec>& L, std::vector<Vec>& R, const Vec& end) {
        L.push_back(end); R.push_back(end);
        auto tri = [](const Vec& a, const Vec& b, const Vec& c) { return -Cross2(a, b, c); };
        Vec apex = start, left = L[0], right = R[0];
        int apexI = 0, leftI = 0, rightI = 0;
        for (int i = 1; i < (int)L.size() && path.size() < 512; i++) {
            const Vec& pl = L[i]; const Vec& pr = R[i];
            if (tri(apex, right, pr) <= 0) {
                if (Same2(apex, right) || tri(apex, left, pr) > 0) { right = pr; rightI = i; }
                else {
                    path.push_back(left); if (marks) marks->push_back(PathMark()); apex = left; apexI = leftI;
                    left = right = apex; leftI = rightI = apexI; i = apexI; continue;
                }
            }
            if (tri(apex, left, pl) >= 0) {
                if (Same2(apex, left) || tri(apex, right, pl) < 0) { left = pl; leftI = i; }
                else {
                    path.push_back(right); if (marks) marks->push_back(PathMark()); apex = right; apexI = rightI;
                    left = right = apex; leftI = rightI = apexI; i = apexI; continue;
                }
            }
        }
        if (!Same2(path.back(), end)) { path.push_back(end); if (marks) marks->push_back(PathMark()); }
    };
    // Portals from start to goal, each with its left and right ends seen from the poly it is left through; a climb
    // or drop ends one stretch at its takeoff and starts the next at its landing.
    std::vector<Vec> L, R;
    Vec segStart = from;
    L.push_back(from); R.push_back(from);
    int prev = s;
    for (int c : chain) {
        const NavPortal& l = d->polys[prev].links[nodes[c].via];
        if (l.jump) {
            Vec a = l.a, b = l.b; a.z += 88; b.z += 88;
            funnel(segStart, L, R, a);
            path.push_back(b);
            if (marks) { PathMark m; m.jump = l.jump; m.from = prev; m.to = c; marks->push_back(m); }
            segStart = b; L.clear(); R.clear(); L.push_back(b); R.push_back(b);
            prev = c;
            continue;
        }
        Vec a = l.a, b = l.b;
        // 60 cm off door frames and corners: the body is about 35 cm wide each side, and an open door leaf takes
        // some of a doorway. Narrower gaps are crossed in the middle.
        float len = Dist2D(a, b), inset = (std::min)(60.0f, len / 2 - 1);
        if (len > 2 && inset > 0) {
            float f = inset / len;
            Vec a2{ a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f };
            Vec b2{ b.x + (a.x - b.x) * f, b.y + (a.y - b.y) * f, b.z + (a.z - b.z) * f };
            a = a2; b = b2;
        }
        a.z += 88; b.z += 88;      // floor to standing height, like the pawn's own location
        const Vec& pc = d->polys[prev].c; const Vec& nc = d->polys[c].c;
        if (Cross2(pc, nc, a) > 0) { L.push_back(a); R.push_back(b); } else { L.push_back(b); R.push_back(a); }
        prev = c;
    }
    funnel(segStart, L, R, to);
    (void)jumpsUsable;
    return true;
}
