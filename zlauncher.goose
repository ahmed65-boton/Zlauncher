// Zlauncher v1.0.0; requires zlauncher_win.c
import std;
import os;
import json;

// Native bridge uses NUL-terminated byte strings. No third-party DLLs.
extern fn zl_install(mc: const u8&, java: const u8&, version: const u8&) -> i32;
extern fn zl_preferences(preset: i32, small: i32, java_mode: i32) -> i32;
extern fn zl_create_dir(path: const u8&) -> i32;
extern fn zl_png(data: const u8&, size: i64) -> i32;
extern fn zl_password(path: const u8&, create: i32) -> i32;
extern fn zl_spawn(java: const u8&, cmd: u8&, cwd: const u8&, threads: const u8&, mesa: i32) -> i32;

fn reserved_name(s: const u8[:]) -> bool {
    var stem: u8[>..] = [];
    for c in s {
        if c == '.' { break; }
        if c >= 'a' && c <= 'z' { stem.push(c - 32); }
        else { stem.push(c); }
    }
    if stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" { return true; }
    if stem.len == 4 {
        if (stem[..3] == "COM" || stem[..3] == "LPT") && stem[3] >= '1' && stem[3] <= '9' { return true; }
    }
    return false;
}
fn valid_id(s: const u8[:]) -> bool {
    if s.len == 0 || s.len > 80 || s == "." || s == ".." { return false; }
    for c in s {
        if !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') { return false; }
    }
    return s[0] != '.' && s[s.len-1] != '.' && !reserved_name(s);
}
fn valid_name(s: const u8[:]) -> bool {
    if s.len == 0 || s.len > 16 || !valid_id(s) { return false; }
    for c in s { if c == '-' || c == '.' { return false; } }
    return true;
}
fn field(n: json::Node?, key: const u8[:]) -> const u8[:] {
    let s, ok = json::as_string(json::member(n, key));
    return s;
}
fn prompt(label: const u8[:], out: u8[>..]&) {
    write_stdout(label); flush_stdout();
    if !read_line(out) { abort("Input ended"); }
}
fn skin_copy(src: const u8[:], dest: const u8[:]) {
    var bytes: u8[>..] = [];
    if !read_file(src, bytes) { abort("Cannot read skin"); }
    if bytes.len < 33 || bytes.len > 1048576 { abort("Invalid skin size"); }
    if zl_png(bytes[0], bytes.len) != 1 { abort("Invalid PNG structure, CRC or skin dimensions"); }
    if !write_file_atomic(dest, bytes) { abort("Cannot save skin"); }
}
fn quoted(out: u8[>..]&, s: const u8[:]) {
    // Windows argument quoting, including trailing backslashes.
    out.push('"');
    var slashes = 0;
    for c in s {
        if c == '\\' { slashes += 1; continue; }
        if c == '"' { for i in slashes * 2 + 1 { out.push('\\'); } }
        else { for i in slashes { out.push('\\'); } }
        slashes = 0;
        out.push(c);
    }
    for i in slashes * 2 { out.push('\\'); }
    out.push('"'); out.push(' ');
}
fn same_name(a: const u8[:], b: const u8[:]) -> bool {
    if a.len != b.len { return false; }
    for c,i in a {
        var x = c; var y = b[i];
        if x >= 'A' && x <= 'Z' { x = x + 32; }
        if y >= 'A' && y <= 'Z' { y = y + 32; }
        if x != y { return false; }
    }
    return true;
}
fn supported_version(v: const u8[:]) -> bool {
    return v == "1.8.8" || v == "1.8.9" || v == "1.8.8-OptiFine" || v == "1.8.9-OptiFine" || v == "1.8.8-OptiFine_HD_U_I7" || v == "1.8.9-OptiFine_HD_U_M5";
}
// Resolve by saved Minecraft username, not profile directory name.
// Fail closed for unreadable metadata; duplicate identities are ambiguous.
fn find_identity(mc: const u8[:], username: const u8[:], found: u8[>..]&, canonical: u8[>..]&) {
    let root = str(mc, "\\zlauncher-profiles");
    if !is_dir(root) {
        if file_exists(root) { abort("Invalid profile storage"); }
        return;
    }
    var names: u8[>..] = [];
    if !list_dir(root, names) { abort("Cannot inspect protected profiles"); }
    each_split(names, '\n') {
        if valid_id(it) {
            let folder = str(root, "\\", it);
            if is_dir(folder) {
                let config = str(folder, "\\profile.json");
                var content: u8[>..] = [];
                var nodes: json::Node[>..] = [];
                var strings: u8[>..] = [];
                if !read_file(config, content) { abort("Incomplete profile; repair profile storage before launching"); }
                let profile, err = json::parse(content, nodes, strings);
                guard profile else { abort(err); }
                let name = field(profile, "username");
                if !valid_name(name) { abort("Invalid saved username"); }
                if same_name(name, username) {
                    if found.len > 0 { abort("Duplicate protected username; remove duplicate profiles using -d"); }
                    found.append(it); canonical.append(name);
                }
            }
        }
    };
}
fn stage_skin(mc: const u8[:], folder: const u8[:], username: const u8[:]) {
    let skin = str(folder, "\\skin.png");
    if file_exists(skin) {
        let cache = str(mc, "\\cachedImages"); let skins = str(cache, "\\skins");
        if !make_dir(cache) || !make_dir(skins) { abort("Cannot create skin cache"); }
        skin_copy(skin, str(skins, "\\", username, ".png"));
        print("Skin staged; compatible OfflineSkins client mod required.");
    }
}
fn setup_java(mc: const u8[:], java: u8[>..]&) {
    var m = str(mc); m.push(0);
    var j = str(java); j.push(0);
    var v = str("java8"); v.push(0);
    if zl_install(m[0],j[0],v[0]) != 1 { abort("Java 8 setup failed"); }
    java.clear();
    if !read_file(str(mc,"\\zlauncher-cache\\java8-path.txt"),java) { abort("Cannot read selected Java path"); }
    if !file_exists(java) { abort("Selected Java not found"); }
}
fn setup_mesa(mc: const u8[:], java: const u8[:]) {
    var m = str(mc); m.push(0);
    var j = str(java); j.push(0);
    var v = str("mesa3d"); v.push(0);
    if zl_install(m[0],j[0],v[0]) != 1 { abort("Mesa3D setup failed"); }
}
fn main() {
    let a = args();
    for v in a {
        if v == "--help" || v == "-h" {
            print("Zlauncher v1.0.0 - Zero-Overhead Minecraft Launcher\nMinecraft 1.8.8 / 1.8.9 | OptiFine | llvmpipe ready\n\nUsage:\n  zlauncher.exe [username] [version] [flags]\n\nExamples:\n  zlauncher.exe                       -> Interactive launch\n  zlauncher.exe Steve                 -> 1.8.8 as Steve\n  zlauncher.exe Steve 1.8.9           -> 1.8.9 as Steve\n  zlauncher.exe Steve 1.8.8-OptiFine   -> OptiFine 1.8.8\n  zlauncher.exe Steve 1.8.9-OptiFine   -> OptiFine 1.8.9\n  zlauncher.exe Steve 1.8.9 -of -t 6 -> OptiFine 1.8.9\n\nFlags:\n  -t, --threads <N>   Set llvmpipe threads (default: 6)\n  -h, --help          Show this message\n  -of, --optifine     Select OptiFine for 1.8.8 or 1.8.9\n\nProfiles:\n  -c  | profile create <ID>          Create a protected profile\n  -l  | profile list                 List saved profiles\n  -p  | profile launch <ID>          Launch a saved profile\n  -s  | profile skin <ID> <PNG>      Set a custom skin\n  -pw | profile password <ID>        Change profile password\n  -d  | profile delete <ID>          Delete a profile\n\nMesa3D:\n  -c <ID> -mesa3d    Create a profile with Mesa desktop OpenGL\n  -mesa3d=<ID>       Enable Mesa for an existing protected profile\n  -mesa3d=all        Enable Mesa globally (including future profiles)\n\nFeatures:\n  Automatic Eclipse Temurin JDK 8 setup\n  Automatic Minecraft installation\n  Automatic OptiFine installation\n  Custom usernames and skins (compatible skin mod required)\n  Steve is a built-in password-free guest; other first-time direct username launches create password-protected profiles\n  Interactive Java executable selection (javaw.exe / java.exe)\n  Offline legacy editions only; licensed copies only\n  Selectable 800x600 / 640x480 windowed resolution (F11 fullscreen still available)\n  Java heap: 512 MB - 1024 MB\n  Zero background launcher processes\n\nEnvironment:\n  ZLAUNCHER_MC        Minecraft directory\n  ZLAUNCHER_JAVA      Java 8 javaw.exe path\n  ZLAUNCHER_NATIVES   Extracted native libraries directory");
            return;
        }
    }
    var mc: u8[>..] = [];
    if !env("ZLAUNCHER_MC", mc) {
        if !env("APPDATA", mc) { abort("Set ZLAUNCHER_MC"); }
        mc.append("\\.minecraft");
    }
    var java: u8[>..] = [];
    if !env("ZLAUNCHER_JAVA", java) { java.append("auto"); }
    var mesa = file_exists(str(mc, "\\zlauncher-mesa-all"));
    var mesa_setup = false;
    var mesa_target: u8[>..] = [];
    if a.len > 1 {
        if a[1].len > 8 && a[1][..8] == "-mesa3d=" {
            if a.len != 2 { abort("Specify one Mesa target"); }
            mesa_target.append(a[1][8..]);
            if !valid_id(mesa_target) { abort("Invalid Mesa profile ID"); }
            mesa_setup = true;
        }
    }
    if mesa_setup {
        var marker = str(mc, "\\zlauncher-mesa-all");
        if mesa_target != "all" {
            let folder = str(mc, "\\zlauncher-profiles\\", mesa_target);
            if !file_exists(str(folder,"\\profile.json")) { abort("Profile not found"); }
            var secret = str(folder,"\\password.bin"); secret.push(0);
            if zl_password(secret[0],0) != 1 { return; }
            marker.clear(); format(marker,folder,"\\mesa3d.enabled");
        }
        setup_java(mc,java);
        setup_mesa(mc,java);
        if !write_file_atomic(marker,"enabled") { abort("Cannot save Mesa preference"); }
        print("Mesa3D enabled: ",mesa_target); return;
    }
    var username: u8[>..] = [];
    var version: u8[>..] = [];
    var threads: u8[>..] = [];
    let interactive = a.len == 1;
    var interactive_of = false;
    var preset: i32 = 0;
    var small: i32 = 0;
    var java_mode: i32 = 0;
    var fresh_profile = false;
    var selected: u8[>..] = [];
    var pos = 1;
    var action: u8[>..] = [];
    var idpos = 2;
    if a.len > 1 {
        if a[1] == "profile" {
            if a.len < 3 { abort("Specify profile action"); }
            action.append(a[2]); idpos = 3;
        } else if a[1] == "-c" { action.append("create"); }
        else if a[1] == "-l" { action.append("list"); }
        else if a[1] == "-p" { action.append("launch"); }
        else if a[1] == "-s" { action.append("skin"); }
        else if a[1] == "-pw" { action.append("password"); }
        else if a[1] == "-d" { action.append("delete"); }
    }
    if action == "launch" && a.len > idpos && same_name(a[idpos],"Steve") && !is_dir(str(mc,"\\zlauncher-profiles\\",a[idpos])) {
        action.clear(); username.append("Steve"); pos = idpos + 1;
    }
    if action.len > 0 {
        if action != "create" && action != "list" && action != "launch" && action != "skin" && action != "password" && action != "delete" { abort("Unknown profile action"); }
        if action == "list" && a.len != idpos { abort("Unexpected profile list arguments"); }
        if (action == "password" || action == "delete") && a.len != idpos + 1 { abort("Specify exactly one profile ID"); }
        if action == "skin" && a.len != idpos + 2 { abort("Specify profile ID and PNG path"); }
        let root = str(mc, "\\zlauncher-profiles");
        if !make_dir(mc) || !make_dir(root) { abort("Cannot create profile directory"); }
        if action == "list" {
            var guest_id: u8[>..] = []; var guest_name: u8[>..] = [];
            find_identity(mc,"Steve",guest_id,guest_name);
            if guest_id.len == 0 { print("Steve (Guest)"); }
            var names: u8[>..] = [];
            if !list_dir(root, names) { abort("Cannot list profiles"); }
            each_split(names, '\n') {
                if valid_id(it) {
                    let candidate = str(root, "\\", it);
                    if is_dir(candidate) && file_exists(str(candidate, "\\profile.json")) && file_exists(str(candidate, "\\password.bin")) {
                        var record: u8[>..] = [];
                        var content: u8[>..] = [];
                        var nodes: json::Node[>..] = [];
                        var strings: u8[>..] = [];
                        if read_file(str(candidate, "\\password.bin"), record) && record.len == 48 && read_file(str(candidate, "\\profile.json"), content) {
                            let profile, error = json::parse(content, nodes, strings);
                            if profile && valid_name(field(profile, "username")) && valid_id(field(profile, "version")) { print(it); }
                        }
                    }
                }
            };
            return;
        }
        if a.len <= idpos || !valid_id(a[idpos]) { abort("Invalid profile ID"); }
        let folder = str(root, "\\", a[idpos]);
        let config = str(folder, "\\profile.json");
        let skin = str(folder, "\\skin.png");
        var secret = str(folder, "\\password.bin"); secret.push(0);
        if action == "create" {
            var enable_mesa = false;
            if a.len == idpos + 2 && a[idpos+1] == "-mesa3d" { enable_mesa = true; }
            else if a.len != idpos + 1 { abort("Usage: -c ID [-mesa3d]"); }
            if is_dir(folder) { abort("Profile already exists"); }
            prompt("Minecraft username: ", username);
            prompt("Version ID: ", version);
            if version.len == 0 { version.append("1.8.8"); }
            if !valid_name(username) || !supported_version(version) { abort("Invalid username or unsupported version"); }
            if same_name(username,"Steve") { abort("Steve is reserved for the built-in guest profile"); }
            var existing: u8[>..] = []; var existing_name: u8[>..] = [];
            find_identity(mc, username, existing, existing_name);
            if existing.len > 0 { abort("Username already belongs to a protected profile"); }
            var data: u8[>..] = [];
            data.append("{\"username\":"); json::format_string(data, username);
            data.append(",\"version\":"); json::format_string(data, version); data.append("}");
            if enable_mesa { setup_java(mc,java); setup_mesa(mc,java); }
            var folder_c = str(folder); folder_c.push(0);
            if zl_create_dir(folder_c[0]) != 1 { abort("Profile already exists or cannot create directory"); }
            if zl_password(secret[0], 1) != 1 {
                if !delete_dir(folder) { write_stderr("Could not remove incomplete profile directory\n"); }
                return;
            }
            if !write_file_atomic(config, data) {
                let removed = delete_file(secret[..secret.len-1]);
                let folder_removed = delete_dir(folder);
                if !removed || !folder_removed { write_stderr("Could not fully remove incomplete profile\n"); }
                abort("Cannot save profile");
            }
            if enable_mesa && !write_file_atomic(str(folder,"\\mesa3d.enabled"),"enabled") { abort("Profile created but Mesa preference could not be saved; use -mesa3d=ID"); }
            print("Profile created"); return;
        }
        if !file_exists(config) { abort("Profile not found"); }
        if zl_password(secret[0], 0) != 1 { return; }
        if action == "password" { if zl_password(secret[0], 1) == 1 { print("Password changed"); } return; }
        if action == "skin" { if a.len != idpos + 2 { abort("Specify PNG path"); } skin_copy(a[idpos+1], skin); print("Skin saved"); return; }
        if action == "delete" {
            let marker = str(folder,"\\mesa3d.enabled");
            if file_exists(marker) && !delete_file(marker) { abort("Cannot delete Mesa preference"); }
            if file_exists(skin) { if !delete_file(skin) { abort("Cannot delete skin"); } }
            if !delete_file(config) || !delete_file(secret[..secret.len-1]) || !delete_dir(folder) { abort("Cannot delete profile completely"); }
            return;
        }
        if action != "launch" { abort("Unknown profile action"); }
        var text: u8[>..] = []; var doc: json::Node[>..] = []; var decoded: u8[>..] = [];
        if !read_file(config, text) { abort("Cannot read profile"); }
        let node, err = json::parse(text, doc, decoded); guard node else { abort(err); }
        username.append(field(node, "username")); version.append(field(node, "version"));
        if !valid_name(username) || !valid_id(version) { abort("Invalid saved profile"); }
        pos = idpos + 1;
    } else {
        if pos < a.len && a[pos].len > 0 && a[pos][0] != '-' { username.append(a[pos]); pos += 1; }
        if pos < a.len && a[pos].len > 0 && a[pos][0] != '-' { version.append(a[pos]); pos += 1; }
    }
    let direct_username = !interactive && action.len == 0 && username.len > 0;
    if interactive {
        let root = str(mc, "\\zlauncher-profiles");
        if !make_dir(mc) || !make_dir(root) { abort("Cannot create profile directory"); }
        var names: u8[>..] = [];
        if !list_dir(root, names) { abort("Cannot list profiles"); }
        var guest_id: u8[>..] = []; var guest_name: u8[>..] = [];
        find_identity(mc,"Steve",guest_id,guest_name);
        print("Select profile:");
        if guest_id.len == 0 { print("@ = Steve (Guest)"); }
        each_split(names, '\n') {
            if valid_id(it) && is_dir(str(root,"\\",it)) {
                if !file_exists(str(root,"\\",it,"\\profile.json")) || !file_exists(str(root,"\\",it,"\\password.bin")) { abort("Incomplete profile; repair profile storage"); }
                var text: u8[>..] = []; var doc: json::Node[>..] = []; var decoded: u8[>..] = [];
                if !read_file(str(root,"\\",it,"\\profile.json"),text) { abort("Cannot read profile"); }
                let node, err = json::parse(text,doc,decoded); guard node else { abort(err); }
                if !valid_name(field(node,"username")) || !supported_version(field(node,"version")) { abort("Invalid saved profile"); }
                print(it," (",field(node,"username"),", ",field(node,"version"),")");
            }
        };
        print("+ = Create profile");
        while true {
            selected.clear(); prompt("Profile ID: ",selected);
            if selected == "+" { break; }
            if guest_id.len == 0 && (selected == "@" || (same_name(selected,"Steve") && !is_dir(str(root,"\\",selected)))) { selected.clear(); selected.append("@"); break; }
            if valid_id(selected) && is_dir(str(root,"\\",selected)) && file_exists(str(root,"\\",selected,"\\profile.json")) { break; }
            print("Select a listed profile ID, @ (if available), or +.");
        }
        if selected == "@" {
            username.append("Steve"); version.append("1.8.9");
        } else if selected == "+" {
            selected.clear();
            prompt("Minecraft username: ",username);
            if !valid_name(username) { abort("Invalid username"); }
            if same_name(username,"Steve") { abort("Steve is the built-in guest; select it from the menu"); }
            selected.append(username); version.append("1.8.9");
            fresh_profile = true;
        } else {
            var text: u8[>..] = []; var doc: json::Node[>..] = []; var decoded: u8[>..] = [];
            if !read_file(str(root,"\\",selected,"\\profile.json"),text) { abort("Cannot read profile"); }
            let node, err = json::parse(text,doc,decoded); guard node else { abort(err); }
            username.append(field(node,"username")); version.append(field(node,"version"));
            if !valid_name(username) || !supported_version(version) { abort("Invalid saved profile"); }
        }
        if selected == "@" { print("Profile: Steve (Guest)"); } else { print("Profile: ",selected); }
        var answer: u8[>..] = [];
        while true {
            answer.clear(); prompt("OF (y/n): ",answer);
            if same_name(answer,"y") || same_name(answer,"n") { break; }
            print("Enter y or n.");
        }
        interactive_of = same_name(answer,"y");
        // Normalize saved OptiFine variants so answering n actually selects vanilla.
        if version[..5] == "1.8.8" { version.clear(); version.append("1.8.8"); }
        else { version.clear(); version.append("1.8.9"); }
    }
    if username.len == 0 { username.append("Player"); }
    if version.len == 0 { version.append("1.8.8"); }
    if !valid_name(username) || !valid_id(version) { abort("Invalid username or version"); }
    if !supported_version(version) { abort("Supported versions: 1.8.8 and 1.8.9, with optional OptiFine"); }
    var matched: u8[>..] = []; var canonical: u8[>..] = [];
    find_identity(mc, username, matched, canonical);
    if matched.len > 0 {
        let folder = str(mc, "\\zlauncher-profiles\\", matched);
        if action == "launch" {
            if !same_name(matched, a[idpos]) { abort("Protected profile identity mismatch"); }
        } else if interactive && fresh_profile {
            abort("Username already belongs to a saved profile; select that profile");
        } else {
            if interactive && !same_name(matched,selected) { abort("Protected profile identity mismatch"); }
            print("Protected profile: ", matched);
            var secret = str(folder, "\\password.bin"); secret.push(0);
            if zl_password(secret[0], 0) != 1 { return; }
        }
        username.clear(); username.append(canonical);
        if file_exists(str(folder,"\\mesa3d.enabled")) { mesa = true; }
        stage_skin(mc, folder, username);
    } else if same_name(username,"Steve") {
        // Only a genuinely unclaimed Steve identity is password-free.
        username.clear(); username.append("Steve");
        print("Guest profile: Steve");
    } else if fresh_profile || direct_username {
        let root = str(mc,"\\zlauncher-profiles");
        if !make_dir(mc) || !make_dir(root) { abort("Cannot create profile directory"); }
        let folder = str(root,"\\",username);
        var folder_c = str(folder); folder_c.push(0);
        var secret = str(folder,"\\password.bin"); secret.push(0);
        var data: u8[>..] = [];
        data.append("{\"username\":"); json::format_string(data,username);
        data.append(",\"version\":"); json::format_string(data,version); data.append("}");
        if zl_create_dir(folder_c[0]) != 1 { abort("Profile ID already exists or cannot create directory; use -c with a different ID"); }
        print("Create password for ",username);
        if zl_password(secret[0],1) != 1 {
            if !delete_dir(folder) { write_stderr("Could not remove incomplete profile directory\n"); }
            return;
        }
        if !write_file_atomic(str(folder,"\\profile.json"),data) {
            let removed = delete_file(secret[..secret.len-1]);
            let folder_removed = delete_dir(folder);
            if !removed || !folder_removed { write_stderr("Could not fully remove incomplete profile\n"); }
            abort("Cannot save profile");
        }
        print("Profile saved: ",username);
    } else if action == "launch" || interactive { abort("Protected profile could not be resolved"); }
    if interactive {
        var choice: u8[>..] = [];
        print("1 = Low, 2 = Balanced, 3 = Quality");
        while true {
            choice.clear(); prompt("Graphics Preset Level (1-3): ",choice);
            if choice == "1" { preset = 1; break; }
            if choice == "2" { preset = 2; break; }
            if choice == "3" { preset = 3; break; }
            print("Enter 1, 2 or 3.");
        }
        print("1 = 800x600, 2 = 640x480");
        while true {
            choice.clear(); prompt("Resolution: ",choice);
            if choice == "1" || choice == "800x600" { break; }
            if choice == "2" || choice == "640x480" { small = 1; break; }
            print("Enter 1 or 2.");
        }
        print("1 = javaw.exe, 2 = java.exe");
        while true {
            choice.clear(); prompt("Java executable: ",choice);
            if choice == "1" || same_name(choice,"javaw") || same_name(choice,"javaw.exe") { java_mode = 1; break; }
            if choice == "2" || same_name(choice,"java") || same_name(choice,"java.exe") { java_mode = 2; break; }
            print("Enter 1 or 2.");
        }
    }
    if zl_preferences(preset,small,java_mode) != 1 { abort("Cannot set launch preferences"); }
    var optifine = interactive_of;
    while pos < a.len {
        if a[pos] == "--threads" || a[pos] == "-t" {
            if pos + 1 >= a.len || threads.len > 0 { abort("Specify thread count once"); }
            threads.append(a[pos+1]); pos += 2;
        } else if a[pos] == "--optifine" || a[pos] == "-of" {
            optifine = true; pos += 1;
        } else { abort("Invalid flags; use -h for help"); }
    }
    if threads.len == 0 { threads.append("6"); }
    if optifine {
        if version == "1.8.8" || version == "1.8.9" { version.append("-OptiFine"); }
        else if version != "1.8.8-OptiFine" && version != "1.8.9-OptiFine" && version != "1.8.8-OptiFine_HD_U_I7" && version != "1.8.9-OptiFine_HD_U_M5" { abort("OptiFine shortcut supports only 1.8.8 and 1.8.9"); }
    }
    var count = 0;
    for c in threads { if c < '0' || c > '9' || count > 256 { abort("Invalid thread count"); } count = count * 10 + (c - '0'); }
    if count < 1 || count > 256 { abort("Invalid thread count"); }
    setup_java(mc,java);
    if version == "1.8.8-OptiFine" { version.clear(); version.append("1.8.8-OptiFine_HD_U_I7"); }
    if version == "1.8.9-OptiFine" { version.clear(); version.append("1.8.9-OptiFine_HD_U_M5"); }
    var install_mc = str(mc); install_mc.push(0);
    var install_java = str(java); install_java.push(0);
    var install_version = str(version); install_version.push(0);
    if zl_install(install_mc[0],install_java[0],install_version[0]) != 1 { abort("Minecraft setup failed"); }
    if mesa {
        setup_mesa(mc,java);
        java.clear(); format(java,mc,"\\zlauncher-cache\\mesa-java\\bin\\javaw.exe");
    }
    var current: u8[>..] = []; current.append(version);
    var mainclass: u8[>..] = []; var asset: u8[>..] = []; var base: u8[>..] = [];
    var cp: u8[>..] = []; var seen: u8[>..] = [];
    var depth = 0;
    while true {
        depth += 1; if depth > 8 || !valid_id(current) { abort("Invalid inheritance"); }
        var text: u8[>..] = []; var doc: json::Node[>..] = []; var decoded: u8[>..] = [];
        if !read_file(str(mc, "\\versions\\", current, "\\", current, ".json"), text) { abort("Version JSON missing"); }
        let node, err = json::parse(text, doc, decoded); guard node else { abort(err); }
        if mainclass.len == 0 { mainclass.append(field(node,"mainClass")); }
        if asset.len == 0 { asset.append(field(json::member(node,"assetIndex"),"id")); }
        if asset.len == 0 { asset.append(field(node,"assets")); }
        if base.len == 0 { base.append(field(node,"jar")); }
        let libs = json::member(node,"libraries");
        if libs {
            json::each(libs) { lib =>
                var allowed = true;
                let rules = json::member(lib,"rules");
                if rules {
                    // Minecraft: rules present => default deny; last matching rule wins.
                    allowed = false;
                    json::each(rules) { rule =>
                        let platform = json::member(rule,"os");
                        let name = field(platform,"name"); let arch = field(platform,"arch");
                        if (name == "" || name == "windows") && (arch == "" || arch == "x86_64" || arch == "amd64") && !json::member(platform,"version") && !json::member(rule,"features") { allowed = field(rule,"action") == "allow"; }
                    };
                }
                if allowed {
                    let name = field(lib,"name");
                    var p = -1; var q = -1; var r = -1;
                    for c,i in name { if c == ':' { if p < 0 { p = i; } else if q < 0 { q = i; } else if r < 0 { r = i; } } }
                    if p > 0 && q > p+1 {
                        var key = str(name[..q]); if r >= 0 { key.append(name[r..]); }
                        var duplicate = false; each_split(seen, '\n') { if it == key { duplicate = true; } };
                        if !duplicate {
                            let path = field(json::member(json::member(lib,"downloads"),"artifact"),"path");
                            var jar = str(mc,"\\libraries\\");
                            if path.len > 0 { jar.append(path); }
                            else {
                                for c in name[..p] { jar.push(if c == '.' { '/' } else { c }); }
                                let artifact = name[p+1..q]; let v = name[q+1..if r < 0 { name.len } else { r }];
                                format(jar,"/",artifact,"/",v,"/",artifact,"-",v);
                                if r >= 0 { format(jar,"-",name[r+1..]); } jar.append(".jar");
                            }
                            if file_exists(jar) { if cp.len > 0 { cp.push(';'); } cp.append(jar); seen.append(key); seen.push('\n'); }
                            else if !json::member(lib,"natives") || path.len > 0 { abort(str("Missing library: ",jar)); }
                        }
                    }
                }
            };
        }
        let parent = field(node,"inheritsFrom");
        if parent.len == 0 { if base.len == 0 { base.append(current); } break; }
        // Copy bytes before clearing the buffer potentially borrowed by parent.
        var next_version: u8[>..] = [];
        next_version.append(parent);
        current.clear();
        current.append(next_version);
    }
    if !valid_id(base) || mainclass.len == 0 || !valid_id(asset) { abort("Incomplete metadata"); }
    let client = str(mc,"\\versions\\",base,"\\",base,".jar");
    if !file_exists(client) { abort("Missing client JAR"); }
    if cp.len > 0 { cp.push(';'); } cp.append(client);
    var natives: u8[>..] = [];
    if !env("ZLAUNCHER_NATIVES",natives) { format(natives,mc,"\\versions\\",base,"\\natives"); }
    if !is_dir(natives) { abort("Extract natives and set ZLAUNCHER_NATIVES"); }
    let assets = str(mc,"\\assets");
    if !file_exists(str(assets,"\\indexes\\",asset,".json")) { abort("Missing asset index"); }
    var cmd: u8[>..] = [];
    quoted(cmd,java); cmd.append("-Xmx1024M -Xms512M "); quoted(cmd,str("-Djava.library.path=",natives));
    var logarg: u8[>..] = [];
    if !read_file(str(mc,"\\versions\\",base,"\\zlauncher-logarg.txt"),logarg) { abort("Missing safe logging configuration"); }
    quoted(cmd,logarg);
    quoted(cmd,str("-javaagent:",mc,"\\zlauncher-cache\\window-lock.jar"));
    cmd.append("-cp "); quoted(cmd,cp); quoted(cmd,mainclass);
    cmd.append("--username "); quoted(cmd,username); cmd.append("--version "); quoted(cmd,version);
    cmd.append("--gameDir "); quoted(cmd,mc); cmd.append("--assetsDir "); quoted(cmd,assets);
    cmd.append("--assetIndex "); quoted(cmd,asset); cmd.append("--accessToken 0 --userType legacy --userProperties \"{}\" ");
    if small == 1 { cmd.append("--width 640 --height 480 "); }
    else { cmd.append("--width 800 --height 600 "); }
    cmd.append("--uuid 00000000000000000000000000000000 ");
    if mainclass == "net.minecraft.launchwrapper.Launch" { cmd.append("--tweakClass optifine.OptiFineTweaker "); }
    if cmd.len >= 32767 { abort("Command line too long"); }
    cmd.push(0); java.push(0); mc.push(0); threads.push(0);
    if zl_spawn(java[0],cmd[0],mc[0],threads[0],if mesa { 1 } else { 0 }) != 1 { abort("Java launch failed"); }
}
