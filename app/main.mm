// main.mm: "Hey, Stranger.app" for everybody. It holds the engine only. The first time, the player picks their own Disc 1 and the game is made
// on their Mac with Apple's Command Line Tools; later it opens at once.
//   Resources/motor: njrecomp, lib/ (the engine, compiled), runtime/ and recomp/ (headers), version.txt
//   ~/Library/Application Support/Hey, Stranger: juego/ (the program), jugar/ (settings and saves), obra/ (while it is made)
// Without a window, for tests: HeyStranger --crear <disc> <folder> [stop after s] | --foto <png> <state>
#import <Cocoa/Cocoa.h>
#import <CommonCrypto/CommonDigest.h>
#include <atomic>
#include <algorithm>
#include <bit>
#include <fcntl.h>
#include <mutex>
#include <set>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include "runtime/disc_image.h"

extern char **environ;
static NSString *T(NSString *es, NSString *en) {
    static const BOOL e = [NSLocale.preferredLanguages.firstObject hasPrefix:@"es"];
    return e ? es : en;
}

// ---------------------------------------------------------------- where each function starts and ends (tools/make_bounds.py)
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static std::string bounds(const std::vector<uint8_t> &dol) {
    struct Part { bool code; uint32_t addr; std::vector<uint32_t> w; };
    std::vector<Part> parts;
    for (int i = 0; i < 18; ++i) {
        const uint32_t off = be32(&dol[4 * i]), addr = be32(&dol[4 * (18 + i)]), size = be32(&dol[4 * (36 + i)]);
        if (!off || !size || (uint64_t)off + size > dol.size()) continue;
        Part p{i < 7, addr, {}};
        for (uint32_t k = 0; k + 4 <= size; k += 4) p.w.push_back(be32(&dol[off + k]));
        parts.push_back(std::move(p));
    }
    struct Branch { uint32_t to; bool cond, link; };
    auto branch = [](uint32_t op, uint32_t pc, Branch &b) {
        const uint32_t kind = op >> 26;
        uint32_t d;
        if (kind == 18) { d = op & 0x03FFFFFC; d -= (d & 0x02000000) << 1; }
        else if (kind == 16) { d = op & 0xFFFC; d -= (d & 0x8000) << 1; }
        else return false;
        b = {op & 2 ? d : pc + d, kind == 16, (op & 1) != 0};
        return true;
    };
    auto ends = [](uint32_t op) { return op == 0x4E800020 || op == 0x4E800420 || op == 0x4C000064 || op == 0 || (op >> 26 == 18 && !(op & 1)); };
    auto prologue = [](uint32_t op) { return op == 0x7C0802A6 || op >> 16 == 0x9421; };
    std::set<uint32_t> calls, pointers;
    Branch b;
    for (const Part &p : parts)
        for (size_t k = 0; k < p.w.size(); ++k)
            if (!p.code) pointers.insert(p.w[k]);
            else if (branch(p.w[k], p.addr + 4 * (uint32_t)k, b) && b.link) calls.insert(b.to);
    std::string out = "Name,Location,Size\n";
    auto row = [&](uint32_t a, uint32_t e) {
        char t[64];
        snprintf(t, sizeof t, "fn_%08X,0x%08X,%u\n", a, a, e - a);
        out += t;
    };
    for (const Part &p : parts) {
        if (!p.code) continue;
        bool open = false, table = false;
        uint32_t start = 0;
        int64_t reach = 0;
        for (size_t k = 0; k < p.w.size(); ++k) {
            const uint32_t op = p.w[k], pc = p.addr + 4 * (uint32_t)k;
            if (open && (k == 0 || ends(p.w[k - 1]))) {
                const bool one = table && pointers.count(pc) && !prologue(op);
                if (op == 0 || calls.count(pc) || (reach < pc && !one && (!table || prologue(op)))) { row(start, pc); open = false; }
            }
            if (!open) {
                if (op == 0) continue;
                open = true; start = pc; reach = 0; table = false;
            }
            table |= op == 0x4E800420;
            if (branch(op, pc, b) && !b.link && (b.cond || !calls.count(b.to)) && (b.cond || (int64_t)b.to - pc < 0x8000)) reach = std::max(reach, (int64_t)b.to);
        }
        if (open) row(start, p.addr + 4 * (uint32_t)p.w.size());
    }
    return out;
}

// ---------------------------------------------------------------- making the game
struct Obra {
    NSString *base, *motor, *version;
    std::function<void(double, NSString *)> avance = [](double, NSString *) {};
    std::atomic<bool> parar{false};
    std::mutex m;
    std::set<pid_t> hijos;
    NSString *fallo = nil, *detalle = nil;
    bool faltan_herramientas = false;

    NSString *en(NSString *x) { return [base stringByAppendingPathComponent:x]; }
    NSString *paquete() { return en(@"juego/Hey, Stranger.app"); }
    NSString *programa() { return [paquete() stringByAppendingPathComponent:@"Contents/MacOS/juego"]; }
    bool no(NSString *f, NSString *d = nil) { std::lock_guard<std::mutex> l(m); if (!fallo) { fallo = f; detalle = d; } return false; }

    bool hecho() {
        NSString *v = [NSString stringWithContentsOfFile:en(@"juego/version.txt") encoding:NSUTF8StringEncoding error:nil];
        return v && [v isEqualToString:version] && access(programa().fileSystemRepresentation, X_OK) == 0;
    }

    // Runs one tool, output to a file. -1: stopped.
    int corre(const std::vector<std::string> &a, NSString *salida, NSString *sdk = nil) {
        std::vector<char *> v;
        for (const std::string &s : a) v.push_back(const_cast<char *>(s.c_str()));
        v.push_back(nullptr);
        std::vector<std::string> e;
        for (char **p = environ; *p; ++p) if (strncmp(*p, "SDKROOT=", 8) && strncmp(*p, "DYLD_", 5) && strncmp(*p, "CPATH=", 6) && strncmp(*p, "CPLUS_INCLUDE_PATH=", 19)) e.push_back(*p);
        if (sdk) e.push_back(std::string("SDKROOT=") + sdk.fileSystemRepresentation);
        std::vector<char *> ev;
        for (std::string &s : e) ev.push_back(s.data());
        ev.push_back(nullptr);
        posix_spawn_file_actions_t f;
        posix_spawn_file_actions_init(&f);
        posix_spawn_file_actions_addopen(&f, 1, salida.fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&f, 1, 2);
        posix_spawnattr_t at;
        posix_spawnattr_init(&at);
        posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT);   // its own group: clang starts others
        pid_t p = 0;
        int r;
        {
            std::lock_guard<std::mutex> l(m);
            if (parar) return -1;
            r = posix_spawn(&p, v[0], &f, &at, v.data(), ev.data());
            if (!r) hijos.insert(p);
        }
        posix_spawn_file_actions_destroy(&f);
        posix_spawnattr_destroy(&at);
        if (r) return 127;
        int st = 0;
        while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
        std::lock_guard<std::mutex> l(m);
        hijos.erase(p);
        return parar ? -1 : WIFEXITED(st) ? WEXITSTATUS(st) : 128;
    }
    void para() {
        std::lock_guard<std::mutex> l(m);
        parar = true;
        for (pid_t p : hijos) kill(-p, SIGTERM);
    }

    // The compiler and the SDK: the Command Line Tools, or the Xcode that is chosen.
    bool herramientas(std::string &cc, NSString *__strong &sdk) {
        NSMutableArray *d = [NSMutableArray arrayWithObject:@"/Library/Developer/CommandLineTools"];
        char l[1024];
        const ssize_t n = readlink("/var/db/xcode_select_link", l, sizeof l - 1);
        if (n > 0) { l[n] = 0; [d addObject:@(l)]; }
        [d addObject:@"/Applications/Xcode.app/Contents/Developer"];
        if (getenv("HS_SIN_HERRAMIENTAS")) [d removeAllObjects];
        for (NSString *x in d) {
            const bool xc = [x hasSuffix:@"Contents/Developer"];
            NSString *c = [x stringByAppendingPathComponent:xc ? @"Toolchains/XcodeDefault.xctoolchain/usr/bin/clang++" : @"usr/bin/clang++"];
            NSString *s = [x stringByAppendingPathComponent:xc ? @"Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk" : @"SDKs/MacOSX.sdk"];
            if (access(c.fileSystemRepresentation, X_OK) || access([s stringByAppendingPathComponent:@"usr/lib/libSystem.tbd"].fileSystemRepresentation, R_OK)) continue;
            cc = c.fileSystemRepresentation;
            sdk = s;
            return true;
        }
        return false;
    }

    static bool entero(nj::runtime::DiscImage &img, const uint8_t *h) {   // a download that was cut has the program but not the last files
        std::vector<uint8_t> fst(std::min(be32(h + 0x428), 4u << 20));
        uint64_t fin = 0;
        uint8_t ultimo;
        if (fst.size() < 12 || !img.read(be32(h + 0x424), fst.data(), fst.size())) return false;
        nj::runtime::walk_fst(fst, [&](const nj::runtime::FstEntry &e) { if (!e.dir) fin = std::max(fin, e.offset + e.size); });
        return fin && img.size() >= fin && img.read(fin - 1, &ultimo, 1);
    }
    // The game asks for Disc 2 as soon as it opens.
    static bool es_disco2(NSString *x) {
        auto img = nj::runtime::DiscImage::open(x.fileSystemRepresentation);
        uint8_t h[0x440];
        return img && img->read(0, h, sizeof h) && !memcmp(h, "G4BE08", 6) && h[6] == 1 && entero(*img, h);
    }
    static NSString *disco2_al_lado(NSString *uno) {
        NSString *d = uno.stringByDeletingLastPathComponent;
        for (NSString *f in [NSFileManager.defaultManager contentsOfDirectoryAtPath:d error:nil])
            if ([@[@"iso", @"gcm", @"rvz"] containsObject:f.pathExtension.lowercaseString] && es_disco2([d stringByAppendingPathComponent:f])) return [d stringByAppendingPathComponent:f];
        return nil;
    }
    bool lee_disco(NSString *disco, std::vector<uint8_t> &dol) {
        auto img = nj::runtime::DiscImage::open(disco.fileSystemRepresentation);
        uint8_t h[0x440];
        if (!img || !img->read(0, h, sizeof h)) return no(T(@"No puedo leer ese archivo como un disco de GameCube", @"This file cannot be read as a GameCube disc"), disco);
        const std::string id((char *)h, 6);
        if (id != "G4BE08") {
            if (id.substr(0, 3) == "G4B") return no(T(@"Es Resident Evil 4, pero de otra región", @"This is Resident Evil 4, but from another region"), T(@"De momento solo sirve la versión de Estados Unidos (G4BE08).", @"Only the USA version (G4BE08) works for now."));
            return no(T(@"Ese disco no es Resident Evil 4 de GameCube", @"This disc is not Resident Evil 4 for GameCube"), disco.lastPathComponent);
        }
        if (h[6] != 0) return no(T(@"Ese es el disco 2", @"This is Disc 2"), T(@"Elige primero el disco 1.", @"Choose Disc 1 first."));
        const uint64_t off = be32(h + 0x420);
        uint8_t d[0x100];
        if (!img->read(off, d, sizeof d)) return no(T(@"El disco está incompleto o dañado", @"The disc image is incomplete or damaged"));
        uint64_t end = 0x100;
        for (int i = 0; i < 18; ++i) if (be32(d + 4 * i) && be32(d + 0x90 + 4 * i)) end = std::max<uint64_t>(end, (uint64_t)be32(d + 4 * i) + be32(d + 0x90 + 4 * i));
        if (end > (16u << 20)) return no(T(@"El disco está incompleto o dañado", @"The disc image is incomplete or damaged"));
        dol.resize(end);
        if (!img->read(off, dol.data(), dol.size())) return no(T(@"El disco está incompleto o dañado", @"The disc image is incomplete or damaged"));
        if (!entero(*img, h)) return no(T(@"El disco está incompleto o dañado", @"The disc image is incomplete or damaged"));
        uint8_t s[CC_SHA1_DIGEST_LENGTH];
        CC_SHA1(dol.data(), (CC_LONG)dol.size(), s);
        char t[41];
        for (int i = 0; i < 20; ++i) snprintf(t + 2 * i, 3, "%02x", s[i]);
        if (strcmp(t, "5aa5385172d976aa1d9348553b1a3fbc2f5d9622")) return no(T(@"El programa de ese disco no es el original", @"The program on this disc is not the original one"), T(@"Puede estar modificado o dañado. Hace falta una copia sin cambios.", @"It may be modified or damaged. An unmodified copy is needed."));
        return true;
    }

    bool crea(NSString *disco, NSString *disco2) {
        NSFileManager *fm = NSFileManager.defaultManager;
        avance(0, T(@"Comprobando el disco…", @"Checking the disc…"));
        std::vector<uint8_t> dol;
        if (!lee_disco(disco, dol)) return false;
        if (!disco2 || !es_disco2(disco2)) return no(T(@"Ese no es el disco 2, o está incompleto", @"This is not Disc 2, or it is incomplete"), disco2.lastPathComponent);
        std::string cc;
        NSString *sdk = nil;
        if (!herramientas(cc, sdk)) {
            faltan_herramientas = true;
            return no(T(@"Faltan las herramientas gratuitas de Apple", @"Apple's free tools are missing"), T(@"Hacen falta para crear el juego en tu Mac.", @"They are needed to make the game on your Mac."));
        }
        [fm createDirectoryAtPath:base withIntermediateDirectories:YES attributes:nil error:nil];
        const char *poco = getenv("HS_LIBRE");
        NSNumber *libre = poco ? @(atoll(poco)) : [[NSURL fileURLWithPath:base] resourceValuesForKeys:@[NSURLVolumeAvailableCapacityForImportantUsageKey] error:nil][NSURLVolumeAvailableCapacityForImportantUsageKey];
        if (libre && libre.longLongValue < 1000000000) return no(T(@"No hay sitio en el disco", @"There is not enough disk space"), T(@"Hace falta 1 GB libre mientras se crea el juego.", @"1 GB must be free while the game is made."));

        // What was made for another engine or by another compiler is of no use.
        NSString *obra = en(@"obra"), *marca = [NSString stringWithFormat:@"%@ %s", version, cc.c_str()], *fmarca = en(@"obra/marca.txt");
        struct stat cs;
        if (!stat(cc.c_str(), &cs)) marca = [marca stringByAppendingFormat:@" %lld %ld", (long long)cs.st_size, cs.st_mtime];
        if (![[NSString stringWithContentsOfFile:fmarca encoding:NSUTF8StringEncoding error:nil] isEqualToString:marca]) [fm removeItemAtPath:obra error:nil];
        if (![fm createDirectoryAtPath:en(@"obra/disco/sys") withIntermediateDirectories:YES attributes:nil error:nil]) return no(T(@"No puedo escribir en tu carpeta", @"Your folder cannot be written"), obra);
        [marca writeToFile:fmarca atomically:YES encoding:NSUTF8StringEncoding error:nil];

        avance(0.02, T(@"Leyendo el programa del juego…", @"Reading the game's program…"));
        NSString *cod = en(@"obra/codigo"), *listo = en(@"obra/codigo-listo.txt");
        if (![fm fileExistsAtPath:listo]) {
            [[NSData dataWithBytes:dol.data() length:dol.size()] writeToFile:en(@"obra/disco/sys/main.dol") atomically:YES];
            const std::string b = bounds(dol);
            [[NSData dataWithBytes:b.data() length:b.size()] writeToFile:en(@"obra/funciones.csv") atomically:YES];
            NSString *(^q)(NSString *) = ^(NSString *x) { return [[x stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"] stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""]; };
            NSString *toml = [NSString stringWithFormat:@"project_name = \"Nightjar\"\ninput_game_dir = \"%@\"\noutput_dir = \"%@\"\nruntime_source_dir = \"%@\"\nsymbols_csv = \"%@\"\n", q(en(@"obra/disco")), q(cod), q([motor stringByAppendingPathComponent:@"runtime"]), q(en(@"obra/funciones.csv"))];
            [toml writeToFile:en(@"obra/juego.toml") atomically:YES encoding:NSUTF8StringEncoding error:nil];
            const int r = corre({[motor stringByAppendingPathComponent:@"njrecomp"].fileSystemRepresentation, en(@"obra/juego.toml").fileSystemRepresentation}, en(@"obra/traducir.txt"));
            if (r < 0) return false;
            if (r) return no(T(@"No se pudo leer el programa del juego", @"The game's program could not be read"), en(@"obra/traducir.txt"));
            [@"" writeToFile:listo atomically:YES encoding:NSUTF8StringEncoding error:nil];
        }

        struct Uno { std::string cpp, o; uint64_t peso; };
        std::vector<Uno> todo;
        std::vector<std::string> objetos;
        uint64_t total = 0;
        std::atomic<uint64_t> van{0};
        for (NSString *f in [fm contentsOfDirectoryAtPath:cod error:nil]) {
            if (![f hasSuffix:@".cpp"]) continue;
            NSString *o = [en(@"obra") stringByAppendingPathComponent:[f stringByAppendingString:@".o"]];
            const uint64_t peso = [fm attributesOfItemAtPath:[cod stringByAppendingPathComponent:f] error:nil].fileSize;
            total += peso;
            objetos.push_back(o.fileSystemRepresentation);
            if ([fm fileExistsAtPath:o]) van += peso;
            else todo.push_back({[cod stringByAppendingPathComponent:f].fileSystemRepresentation, o.fileSystemRepresentation, peso});
        }
        if (objetos.empty()) return no(T(@"No se pudo leer el programa del juego", @"The game's program could not be read"));
        std::sort(todo.begin(), todo.end(), [](const Uno &a, const Uno &b) { return a.peso > b.peso; });
        uint64_t ram = 0;
        size_t n = sizeof ram;
        sysctlbyname("hw.memsize", &ram, &n, nullptr, 0);
        const int hilos = std::clamp((int)std::min<uint64_t>(NSProcessInfo.processInfo.activeProcessorCount / 2, ram / (2ull << 30)), 1, 8);
        NSString *frase = T(@"Creando el juego en tu Mac…", @"Making the game on your Mac…");
        avance(0.05 + 0.9 * van / total, frase);
        std::atomic<size_t> sig{0};
        std::vector<std::thread> t;
        const std::string M = motor.fileSystemRepresentation, C = cod.fileSystemRepresentation;
        for (int i = 0; i < hilos; ++i)
            t.emplace_back([&] {
                for (size_t k; !parar && !fallo && (k = sig++) < todo.size();) @autoreleasepool {
                    const std::string parte = todo[k].o + ".parte";
                    NSString *log = [@(todo[k].o.c_str()) stringByAppendingString:@".txt"];
                    const int r = corre({cc, "-O2", "-DNDEBUG", "-std=gnu++20", "-arch", "arm64", "-mmacosx-version-min=13.0", "-I" + M + "/runtime/include", "-I" + M + "/runtime/src", "-I" + C, "-c", todo[k].cpp, "-o", parte}, log, sdk);
                    if (r < 0) { unlink(parte.c_str()); return; }
                    if (r) { no(T(@"El juego no se pudo crear", @"The game could not be made"), log); return; }
                    rename(parte.c_str(), todo[k].o.c_str());
                    van += todo[k].peso;
                    avance(0.05 + 0.9 * van / total, frase);
                }
            });
        for (auto &x : t) x.join();
        if (parar || fallo) return false;

        avance(0.96, T(@"Terminando…", @"Finishing…"));
        const std::string sale = en(@"obra/juego.parte").fileSystemRepresentation;
        std::vector<std::string> a{cc, "-O2", "-arch", "arm64", "-mmacosx-version-min=13.0", "-Wl,-headerpad_max_install_names", "-o", sale};
        a.insert(a.end(), objetos.begin(), objetos.end());
        for (NSString *l in [[NSString stringWithContentsOfFile:[motor stringByAppendingPathComponent:@"enlazar.txt"] encoding:NSUTF8StringEncoding error:nil] componentsSeparatedByString:@"\n"])
            if (l.length) a.push_back([l hasPrefix:@"lib/"] ? M + "/" + l.UTF8String : std::string(l.UTF8String));
        const int r = corre(a, en(@"obra/unir.txt"), sdk);
        if (r < 0) return false;
        if (r) return no(T(@"El juego no se pudo crear", @"The game could not be made"), en(@"obra/unir.txt"));

        // A small application around it, for the name and the icon.
        NSString *nuevo = en(@"obra/Hey, Stranger.app"), *cont = [nuevo stringByAppendingPathComponent:@"Contents"];
        [fm removeItemAtPath:nuevo error:nil];
        [fm createDirectoryAtPath:[cont stringByAppendingPathComponent:@"MacOS"] withIntermediateDirectories:YES attributes:nil error:nil];
        [fm createDirectoryAtPath:[cont stringByAppendingPathComponent:@"Resources"] withIntermediateDirectories:YES attributes:nil error:nil];
        [fm copyItemAtPath:[motor stringByAppendingPathComponent:@"juego.plist"] toPath:[cont stringByAppendingPathComponent:@"Info.plist"] error:nil];
        [fm copyItemAtPath:[motor stringByAppendingPathComponent:@"icono.icns"] toPath:[cont stringByAppendingPathComponent:@"Resources/icono.icns"] error:nil];
        if (![fm moveItemAtPath:@(sale.c_str()) toPath:[cont stringByAppendingPathComponent:@"MacOS/juego"] error:nil]) return no(T(@"No puedo escribir en tu carpeta", @"Your folder cannot be written"), obra);
        if (corre({"/usr/bin/codesign", "-f", "-s", "-", nuevo.fileSystemRepresentation}, en(@"obra/firma.txt"))) return parar ? false : no(T(@"El juego no se pudo crear", @"The game could not be made"), en(@"obra/firma.txt"));
        [fm removeItemAtPath:en(@"juego") error:nil];
        [fm createDirectoryAtPath:en(@"juego") withIntermediateDirectories:YES attributes:nil error:nil];
        if (![fm moveItemAtPath:nuevo toPath:paquete() error:nil]) return no(T(@"No puedo escribir en tu carpeta", @"Your folder cannot be written"), base);
        [fm copyItemAtPath:[motor stringByAppendingPathComponent:@"assets"] toPath:en(@"juego/assets") error:nil];
        NSString *datos = en(@"jugar/perfil/Library/Application Support/Nightjar");
        [fm createDirectoryAtPath:datos withIntermediateDirectories:YES attributes:nil error:nil];
        [disco writeToFile:[datos stringByAppendingPathComponent:@"disc1.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
        [disco2 writeToFile:[datos stringByAppendingPathComponent:@"disc2.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
        if (![fm fileExistsAtPath:en(@"jugar/config.toml")]) [@"[graphics]\ngraphics_api = \"metal-native\"\n" writeToFile:en(@"jugar/config.toml") atomically:YES encoding:NSUTF8StringEncoding error:nil];
        [version writeToFile:en(@"juego/version.txt") atomically:YES encoding:NSUTF8StringEncoding error:nil];
        [fm removeItemAtPath:obra error:nil];
        avance(1, T(@"Listo", @"Ready"));
        return true;
    }

    // Takes the place of this program. Returns only when it could not.
    void abre() {
        NSFileManager *fm = NSFileManager.defaultManager;
        NSString *j = en(@"jugar"), *perfil = en(@"jugar/perfil"), *diario = en(@"jugar/perfil/Library/Application Support/Nightjarjournal.txt");
        [fm createDirectoryAtPath:perfil withIntermediateDirectories:YES attributes:nil error:nil];
        const int llave = open([j stringByAppendingPathComponent:@".abierto"].fileSystemRepresentation, O_RDWR | O_CREAT, 0644);
        if (llave < 0 || flock(llave, LOCK_EX | LOCK_NB)) { if (llave >= 0) close(llave); no(T(@"El juego ya está abierto", @"The game is already open")); return; }
        if ([fm fileExistsAtPath:diario]) { [fm removeItemAtPath:en(@"jugar/registro-anterior.txt") error:nil]; [fm moveItemAtPath:diario toPath:en(@"jugar/registro-anterior.txt") error:nil]; }
        if (chdir(j.fileSystemRepresentation)) { no(T(@"No puedo abrir la carpeta del juego", @"The game's folder cannot be opened"), j); return; }
        setenv("HOME", perfil.fileSystemRepresentation, 1);
        const int s = open("salida.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (s >= 0) { dup2(s, 1); dup2(s, 2); close(s); }
        const char *c = strdup(programa().fileSystemRepresentation);
        execl(c, c, (char *)0);
        no(T(@"El juego no se pudo abrir", @"The game could not be opened"), @(strerror(errno)));
    }
};

static Obra *obra_nueva(NSString *base) {
    Obra *o = new Obra;
    o->base = base;
    o->motor = [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"motor"];
    o->version = [NSString stringWithContentsOfFile:[o->motor stringByAppendingPathComponent:@"version.txt"] encoding:NSUTF8StringEncoding error:nil] ?: @"?";
    return o;
}

// ---------------------------------------------------------------- the window
enum Estado { Pide, Hace, Falta, Falla, Pide2 };
@interface Ventana : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property NSWindow *w;
@property NSTextField *titulo, *texto, *pie;
@property NSProgressIndicator *barra;
@property NSButton *uno, *dos;
@property Obra *obra;
@property Estado estado;
@property NSString *disco, *disco2;
@property BOOL cierra;
@end

@implementation Ventana
- (NSTextField *)letra:(NSRect)r tam:(CGFloat)t gruesa:(BOOL)g color:(NSColor *)c {
    NSTextField *f = [NSTextField wrappingLabelWithString:@""];
    f.frame = r;
    f.font = g ? [NSFont boldSystemFontOfSize:t] : [NSFont systemFontOfSize:t];
    f.textColor = c;
    f.selectable = NO;
    [self.w.contentView addSubview:f];
    return f;
}
- (NSButton *)boton:(NSRect)r accion:(SEL)a {
    NSButton *b = [NSButton buttonWithTitle:@"" target:self action:a];
    b.frame = r;
    b.controlSize = NSControlSizeLarge;
    [self.w.contentView addSubview:b];
    return b;
}
- (void)monta {
    self.w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 600, 300) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable backing:NSBackingStoreBuffered defer:YES];
    self.w.title = @"Hey, Stranger";
    self.w.delegate = self;
    self.w.releasedWhenClosed = NO;
    NSImageView *i = [[NSImageView alloc] initWithFrame:NSMakeRect(28, 140, 128, 128)];
    i.image = [[NSImage alloc] initWithContentsOfFile:[self.obra->motor stringByAppendingPathComponent:@"icono.icns"]];
    i.imageScaling = NSImageScaleProportionallyUpOrDown;
    [self.w.contentView addSubview:i];
    self.titulo = [self letra:NSMakeRect(180, 222, 392, 46) tam:18 gruesa:YES color:NSColor.labelColor];
    self.texto = [self letra:NSMakeRect(180, 112, 392, 104) tam:13 gruesa:NO color:NSColor.labelColor];
    self.barra = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(180, 92, 392, 20)];
    self.barra.indeterminate = NO;
    self.barra.maxValue = 1;
    [self.w.contentView addSubview:self.barra];
    self.pie = [self letra:NSMakeRect(180, 70, 392, 18) tam:11 gruesa:NO color:NSColor.secondaryLabelColor];
    self.uno = [self boton:NSMakeRect(392, 18, 184, 34) accion:@selector(primero)];
    self.uno.keyEquivalent = @"\r";
    self.dos = [self boton:NSMakeRect(212, 18, 172, 34) accion:@selector(segundo)];
}
- (void)pon:(Estado)e {
    self.estado = e;
    self.barra.hidden = self.pie.hidden = e != Hace;
    self.dos.hidden = e == Pide || e == Hace || e == Pide2;
    if (e == Pide) {
        self.titulo.stringValue = T(@"Elige tu disco 1", @"Choose your Disc 1");
        self.texto.stringValue = T(@"Esta app no incluye el juego. Lo crea en tu Mac a partir de tu propio disco de Resident Evil 4 de GameCube (Estados Unidos), en .iso, .gcm o .rvz. Hacen falta los discos 1 y 2.\n\nSolo se hace una vez y tarda unos minutos.", @"This app does not include the game. It is made on your Mac from your own Resident Evil 4 disc for GameCube (USA), as .iso, .gcm or .rvz. Discs 1 and 2 are needed.\n\nThis is done only once and takes a few minutes.");
        self.uno.title = T(@"Elegir disco 1…", @"Choose Disc 1…");
    } else if (e == Pide2) {
        self.titulo.stringValue = T(@"Ahora elige tu disco 2", @"Now choose your Disc 2");
        self.texto.stringValue = T(@"El disco 1 está bien. El juego necesita los dos y no encontré el 2 en la misma carpeta.", @"Disc 1 is fine. The game needs both, and Disc 2 was not found in the same folder.");
        self.uno.title = T(@"Elegir disco 2…", @"Choose Disc 2…");
    } else if (e == Hace) {
        self.titulo.stringValue = T(@"Creando tu juego", @"Making your game");
        self.texto.stringValue = T(@"Puedes seguir usando la Mac. Si lo paras, la próxima vez continúa donde quedó.", @"You can keep using your Mac. If you stop, it goes on from there next time.");
        self.uno.title = T(@"Parar", @"Stop");
    } else if (e == Falta) {
        self.titulo.stringValue = T(@"Faltan las herramientas gratuitas de Apple", @"Apple's free tools are missing");
        self.texto.stringValue = T(@"Tu Mac las necesita para crear el juego. Pulsa Instalar y acepta en la ventana de macOS: descarga varios cientos de MB y ocupa alrededor de 1,5 GB.\n\nCuando termine, pulsa Continuar.", @"Your Mac needs them to make the game. Press Install and accept in the macOS window: it downloads several hundred MB and takes about 1.5 GB.\n\nWhen it is done, press Continue.");
        self.uno.title = T(@"Instalar…", @"Install…");
        self.dos.title = T(@"Continuar", @"Continue");
    } else {
        self.titulo.stringValue = self.obra->fallo ?: @"";
        self.texto.stringValue = self.obra->detalle ?: @"";
        self.uno.title = T(@"Elegir otro disco…", @"Choose another disc…");
        self.dos.title = T(@"Reintentar", @"Try again");
        self.dos.hidden = !self.disco;
    }
}
- (void)primero {
    if (self.estado == Hace) { self.uno.enabled = NO; self.obra->para(); return; }
    if (self.estado == Falta) { [NSTask launchedTaskWithExecutableURL:[NSURL fileURLWithPath:@"/usr/bin/xcode-select"] arguments:@[@"--install"] error:nil terminationHandler:nil]; return; }
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.message = self.estado == Pide2 ? T(@"Tu disco 2 de Resident Evil 4 (.iso, .gcm o .rvz)", @"Your Resident Evil 4 Disc 2 (.iso, .gcm or .rvz)") : T(@"Tu disco 1 de Resident Evil 4 (.iso, .gcm o .rvz)", @"Your Resident Evil 4 Disc 1 (.iso, .gcm or .rvz)");
    [p beginSheetModalForWindow:self.w completionHandler:^(NSModalResponse r) {
        if (r != NSModalResponseOK) return;
        [self elige:p.URL.path];
    }];
}
- (void)elige:(NSString *)d {
    if (self.estado == Pide2) { self.disco2 = d; [self empieza]; return; }
    self.disco = d;
    std::vector<uint8_t> dol;
    Obra *o = obra_nueva(self.obra->base);
    self.obra = o;
    if (!o->lee_disco(d, dol)) { self.disco = nil; [self pon:Falla]; return; }
    if (!self.disco2) self.disco2 = Obra::disco2_al_lado(d);
    if (!self.disco2) { [self pon:Pide2]; return; }
    [self empieza];
}
// HS_ENSAYO=<folder for pictures>, HS_DISCO, HS_DISCO_MALO: the window goes through its steps by itself, with its own buttons.
- (void)foto:(NSString *)n {
    NSView *c = self.w.contentView.superview;
    NSBitmapImageRep *r = [c bitmapImageRepForCachingDisplayInRect:c.bounds];
    [c cacheDisplayInRect:c.bounds toBitmapImageRep:r];
    [[r representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[NSString stringWithFormat:@"%s/%@.png", getenv("HS_ENSAYO"), n] atomically:YES];
    fprintf(stderr, "[ensayo] %s: %s | %s | %.0f %%\n", n.UTF8String, self.titulo.stringValue.UTF8String, self.texto.stringValue.UTF8String, self.barra.doubleValue * 100);
}
- (void)ensayo {
    static int paso = 0, espera = 0;
    ++espera;
    const int antes = paso;
    const double x = self.barra.doubleValue;
    if (paso == 0 && espera > 3) { [self foto:@"1-inicio"]; [self.uno performClick:nil]; ++paso; }
    else if (paso == 1 && espera > 12) {
        fprintf(stderr, "[ensayo] panel para elegir: %s\n", self.w.attachedSheet ? "abierto" : "NO");
        if (self.w.attachedSheet) [self.w endSheet:self.w.attachedSheet returnCode:NSModalResponseCancel];
        ++paso;
    } else if (paso == 2 && espera > 4) { [self elige:@(getenv("HS_DISCO_MALO"))]; ++paso; }
    else if (paso == 3 && self.estado != Hace) { [self foto:@"2-disco-equivocado"]; ++paso; }
    else if (paso == 4 && espera > 6) { [self elige:@(getenv("HS_DISCO"))]; if (self.estado == Pide2) { [self foto:@"2b-pide-disco-2"]; [self elige:@(getenv("HS_DISCO_MALO"))]; } ++paso; }
    else if (paso == 5 && x > 0.3) { [self foto:@"3-creando"]; [self.uno performClick:nil]; ++paso; }
    else if (paso == 6 && self.estado != Hace) { [self foto:@"4-parado"]; ++paso; }
    else if (paso == 7 && espera > 6) { [self elige:@(getenv("HS_DISCO"))]; ++paso; }
    else if (paso == 8 && espera > 4) { [self foto:@"5-continua"]; ++paso; }
    else if (paso == 9 && x > 0.8) { [self foto:@"6-casi"]; ++paso; }
    if (paso != antes) espera = 0;
}
- (void)segundo { if (self.disco && !self.disco2) [self pon:Pide2]; else [self empieza]; }
- (void)empieza {
    Obra *o = obra_nueva(self.obra->base);
    self.obra = o;
    self.barra.doubleValue = 0;
    self.pie.stringValue = @"";
    self.uno.enabled = YES;
    [self pon:Hace];
    o->avance = [self](double x, NSString *t) {
        dispatch_async(dispatch_get_main_queue(), ^{ self.barra.doubleValue = x; self.pie.stringValue = [NSString stringWithFormat:@"%@  %d %%", t, (int)(x * 100)]; });
    };
    NSString *d = self.disco, *d2 = self.disco2;
    std::thread([self, o, d, d2] {
        @autoreleasepool {
            id act = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated reason:@"Making the game"];
            const bool bien = o->crea(d, d2);
            [NSProcessInfo.processInfo endActivity:act];
            dispatch_async(dispatch_get_main_queue(), ^{
                self.uno.enabled = YES;
                if (self.cierra) { [NSApp replyToApplicationShouldTerminate:YES]; return; }
                if (bien) { [self.w orderOut:nil]; o->abre(); [self.w makeKeyAndOrderFront:nil]; [self pon:Falla]; }
                else if (o->faltan_herramientas) [self pon:Falta];
                else if (o->fallo) { if (!Obra::es_disco2(d2)) self.disco2 = nil; [self pon:Falla]; }
                else [self pon:Pide];
            });
        }
    }).detach();
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    [self monta];
    [self pon:self.obra->fallo ? Falla : Pide];
    [self.w center];
    [self.w makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (getenv("HS_ENSAYO") && getenv("HS_DISCO") && getenv("HS_DISCO_MALO")) [NSTimer scheduledTimerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *t) { [self ensayo]; }];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a { return YES; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)a {
    if (self.estado != Hace) return NSTerminateNow;
    self.cierra = YES;
    self.obra->para();
    return NSTerminateLater;
}
@end

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc >= 4 && !strcmp(argv[1], "--crear")) {
            Obra *o = obra_nueva(@(argv[3]));
            if (o->hecho()) { puts("HECHO"); return 0; }
            std::mutex p;
            o->avance = [&](double x, NSString *t) { std::lock_guard<std::mutex> l(p); printf("%3d %% %s\n", (int)(x * 100), t.UTF8String); fflush(stdout); };
            if (argc > 4) std::thread([o, s = atof(argv[4])] { usleep((useconds_t)(s * 1e6)); o->para(); }).detach();
            const char *d2 = getenv("HS_DISCO2");
            const bool b = o->crea(@(argv[2]), d2 ? @(d2) : Obra::disco2_al_lado(@(argv[2])));
            printf("%s %s | %s\n", b ? "BIEN" : o->parar ? "PARADO" : "FALLO", o->fallo.UTF8String ?: "", o->detalle.UTF8String ?: "");
            return b ? 0 : o->parar ? 4 : 5;
        }
        NSString *base = [NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject stringByAppendingPathComponent:@"Hey, Stranger"];
        if (const char *c = getenv("HS_CARPETA")) base = @(c);   // another folder for the game and the saves
        Obra *o = obra_nueva(base);
        Ventana *v = [Ventana new];
        v.obra = o;
        if (argc >= 4 && !strcmp(argv[1], "--foto")) {   // the window drawn to a file, never shown
            [NSApplication sharedApplication];
            NSApp.activationPolicy = NSApplicationActivationPolicyProhibited;
            [v monta];
            const int e = atoi(argv[3]);
            if (e == Falla) { v.disco = @"x"; o->no(T(@"Ese es el disco 2", @"This is Disc 2"), T(@"Elige primero el disco 1.", @"Choose Disc 1 first.")); }
            [v pon:(Estado)e];
            v.barra.doubleValue = 0.43;
            v.pie.stringValue = T(@"Creando el juego en tu Mac…  43 %", @"Making the game on your Mac…  43 %");
            NSView *c = v.w.contentView;
            [c layoutSubtreeIfNeeded];
            NSBitmapImageRep *r = [c bitmapImageRepForCachingDisplayInRect:c.bounds];
            [c cacheDisplayInRect:c.bounds toBitmapImageRep:r];
            [[r representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(argv[2]) atomically:YES];
            return 0;
        }
        if (o->hecho()) o->abre();   // comes back only with an error
        [NSApplication sharedApplication];
        NSApp.activationPolicy = NSApplicationActivationPolicyRegular;
        NSMenu *barra = [NSMenu new], *m = [NSMenu new];
        NSMenuItem *i = [NSMenuItem new];
        [barra addItem:i];
        i.submenu = m;
        [m addItemWithTitle:T(@"Salir de Hey, Stranger", @"Quit Hey, Stranger") action:@selector(terminate:) keyEquivalent:@"q"];
        NSApp.mainMenu = barra;
        NSApp.delegate = v;
        [NSApp run];
    }
    return 0;
}
