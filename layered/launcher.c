// A game you own, started by the console itself in place of a game installed on it, through kaiHEN's LayeredFS (an experiment).
//
// tools/layered.py builds one of these for each game: LFS_NAME (its folder, /nx2-relink/<name>/), LFS_TITLE (its title id) and
// LFS_KIND (1: a Switch game, 2: a Switch 2 game) are given at the build. The game's code (exefs/: its modules, and stubs for the
// ones it hasn't) and its files (romfs.bin) are on the card in its folder. Started from the homebrew menu, this:
//   1. puts back what an earlier start moved (one game's at a time is in place: the state is /nx2-relink/.layered);
//   2. picks the game that is to be started in its place, the "donor": the game itself when it is installed (then nothing is
//      another game's: its saves are its own); else the title the homebrew menu was started over, when it is of the same kind;
//      else the first installed title of that kind (a Switch game: one with no Switch 2 Edition, which runs in the console's
//      compatibility mode; a Switch 2 game: a 04 title);
//   3. moves the game's exefs/ and romfs.bin into sdmc:/kaihen/contents/<donor's folder>/ (renames on the card: nothing copied),
//      setting aside a folder of mods the donor had there;
//   4. copies the donor's saves to the card, read-only, the first time it is used (its saves are where the game's go);
//   5. asks the system to start the donor, and ends: kaiHEN serves the game's code and files in the donor's place.
// Held at the start, B only puts things back (step 1) and starts nothing.
// What it did is in /nx2-relink/<name>/layered-log.txt.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>

#ifndef LFS_NAME
#error LFS_NAME, LFS_TITLE and LFS_KIND are given by tools/layered.py
#endif

#define HOME "sdmc:/nx2-relink/" LFS_NAME
#define STATE "sdmc:/nx2-relink/.layered"
#define CONTENTS "sdmc:/kaihen/contents"

static FILE *log_file;
static void say(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    if (log_file) vfprintf(log_file, fmt, a), fflush(log_file);
    va_end(a);
}

static int exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static u64 folder_of(u64 id) { return id & ~0xFFFull; }
static int kind_of(u64 id) { return (id >> 56) == 0x04 ? 2 : (id >> 56) == 0x01 ? 1 : 0; }

// ---------------------------------------------------------------- what an earlier start moved, put back
static int put_back(void) {
    FILE *f = fopen(STATE, "r");
    if (!f) return 0;
    char game[64] = {0};
    unsigned long long folder = 0;
    int kept = 0;
    const int got = fscanf(f, "%63s %llx %d", game, &folder, &kept);
    fclose(f);
    if (got != 3) {
        say("the state file %s can't be read: left as it is\n", STATE);
        return -1;
    }
    char at[256], home[256], from[256], to[256];
    snprintf(at, sizeof at, CONTENTS "/%016llx", folder);
    snprintf(home, sizeof home, "sdmc:/nx2-relink/%s", game);
    int bad = 0;
    snprintf(from, sizeof from, "%s/exefs", at), snprintf(to, sizeof to, "%s/exefs", home);
    if (exists(from) && rename(from, to)) say("  %s not moved back to %s\n", from, to), bad = 1;
    snprintf(from, sizeof from, "%s/romfs.bin", at), snprintf(to, sizeof to, "%s/romfs.bin", home);
    if (exists(from) && rename(from, to)) say("  %s not moved back to %s\n", from, to), bad = 1;
    if (!bad) {
        rmdir(at);
        if (kept) {
            snprintf(from, sizeof from, "%s.kept", at);
            if (rename(from, at)) say("  the donor's own mods, %s, not put back as %s\n", from, at), bad = 1;
        }
    }
    if (!bad) remove(STATE);
    say("%s's code and files %s from the place of %016llx\n", game, bad ? "NOT all moved back" : "moved back", folder);
    return bad ? -1 : 0;
}

// ---------------------------------------------------------------- the donor
static int installed(u64 **out) {
    static u64 ids[512];
    int n = 0;
    if (R_FAILED(nsInitialize())) return 0;
    NsApplicationRecord rec[64];
    for (s32 offset = 0; n < 512;) {
        s32 got = 0;
        if (R_FAILED(nsListApplicationRecord(rec, 64, offset, &got)) || got <= 0) break;
        for (s32 k = 0; k < got && n < 512; k++) ids[n++] = rec[k].application_id;
        offset += got;
    }
    nsExit();
    *out = ids;
    return n;
}
static int has(const u64 *ids, int n, u64 id) {
    for (int k = 0; k < n; k++)
        if (folder_of(ids[k]) == folder_of(id)) return 1;
    return 0;
}
// a title fit to be the donor of a game of this kind: a Switch game's must run in compatibility mode (no Switch 2 Edition beside it)
static int fits(const u64 *ids, int n, u64 id) {
    if (kind_of(id) != LFS_KIND) return 0;
    if (LFS_KIND == 1 && has(ids, n, (id & 0x00FFFFFFFFFFFFFFull) | 0x0400000000000000ull)) return 0;
    return 1;
}
static u64 pick(u64 *self) {
    u64 *ids = NULL;
    const int n = installed(&ids);
    u64 me = 0;
    svcGetInfo(&me, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    *self = me;
    say("installed titles: %d; this program was started over %016llx\n", n, (unsigned long long)me);
    if (has(ids, n, LFS_TITLE) && fits(ids, n, LFS_TITLE)) return LFS_TITLE;
    if (me && fits(ids, n, me)) return me;
    for (int k = 0; k < n; k++)
        if (fits(ids, n, ids[k])) return ids[k];
    return 0;
}

// ---------------------------------------------------------------- the donor's saves, copied read-only
static u8 buf[1 << 20];
static void copy_dir(FsFileSystem *fs, const char *from, const char *to, int depth) {
    if (depth > 16) return;
    mkdir(to, 0777);
    FsDir d;
    if (R_FAILED(fsFsOpenDirectory(fs, from, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &d))) return;
    static FsDirectoryEntry list[128];
    s64 total = 0, n = 0;
    FsDirectoryEntry e[32];
    while (R_SUCCEEDED(fsDirRead(&d, &n, 32, e)) && n > 0)
        for (s64 k = 0; k < n && total < 128; k++) list[total++] = e[k];
    fsDirClose(&d);
    FsDirectoryEntry mine[128];
    memcpy(mine, list, sizeof(FsDirectoryEntry) * total);
    for (s64 k = 0; k < total; k++) {
        char src[FS_MAX_PATH], dst[FS_MAX_PATH];
        snprintf(src, sizeof src, "%s%s%s", from, from[strlen(from) - 1] == '/' ? "" : "/", mine[k].name);
        snprintf(dst, sizeof dst, "%s/%s", to, mine[k].name);
        if (mine[k].type == FsDirEntryType_Dir) {
            copy_dir(fs, src, dst, depth + 1);
            continue;
        }
        FsFile f;
        if (R_FAILED(fsFsOpenFile(fs, src, FsOpenMode_Read, &f))) continue;
        FILE *out = fopen(dst, "wb");
        s64 size = 0, at = 0;
        fsFileGetSize(&f, &size);
        while (out && at < size) {
            u64 got = 0;
            const u64 take = (u64)(size - at) < sizeof buf ? (u64)(size - at) : sizeof buf;
            if (R_FAILED(fsFileRead(&f, at, buf, take, FsReadOption_None, &got)) || !got) break;
            fwrite(buf, 1, got, out);
            at += (s64)got;
        }
        if (out) fclose(out);
        fsFileClose(&f);
    }
}
static void back_up_saves(u64 donor) {
    char top[128];
    snprintf(top, sizeof top, "sdmc:/nx2-relink/.donor-saves/%016llx", (unsigned long long)folder_of(donor));
    if (exists(top)) {
        say("the donor's saves were copied before (%s): not again\n", top);
        return;
    }
    mkdir("sdmc:/nx2-relink/.donor-saves", 0777);
    mkdir(top, 0777);
    FsSaveDataInfoReader reader;
    if (R_FAILED(fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User))) {
        say("the system's list of saves can't be read: the donor's saves are NOT copied\n");
        return;
    }
    FsSaveDataInfo info[32];
    int copied = 0;
    for (;;) {
        s64 n = 0;
        if (R_FAILED(fsSaveDataInfoReaderRead(&reader, info, 32, &n)) || n <= 0) break;
        for (s64 k = 0; k < n; k++) {
            if (folder_of(info[k].application_id) != folder_of(donor) || info[k].save_data_type != FsSaveDataType_Account) continue;
            FsSaveDataAttribute attr = {0};
            attr.application_id = info[k].application_id, attr.uid = info[k].uid, attr.save_data_type = FsSaveDataType_Account;
            attr.save_data_rank = FsSaveDataRank_Primary, attr.save_data_index = info[k].save_data_index;
            FsFileSystem fs;
            if (R_FAILED(fsOpenReadOnlySaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &attr))) continue;  // (read-only: nothing written)
            char to[192];
            snprintf(to, sizeof to, "%s/%016llx%016llx", top, (unsigned long long)info[k].uid.uid[1], (unsigned long long)info[k].uid.uid[0]);
            copy_dir(&fs, "/", to, 0);
            fsFsClose(&fs);
            copied++;
        }
    }
    fsSaveDataInfoReaderClose(&reader);
    say("the donor's saves copied, read-only, to %s: %d\n", top, copied);
}

// ---------------------------------------------------------------- the game moved into the donor's place
static int move_in(u64 donor) {
    char at[256], from[256], to[256];
    snprintf(at, sizeof at, CONTENTS "/%016llx", (unsigned long long)folder_of(donor));
    if (!exists(HOME "/exefs/main") || !exists(HOME "/romfs.bin")) {
        say("the game's code or files aren't in " HOME " (exefs/main, romfs.bin; one romfs.bin, not parts: the card is to be exFAT)\n");
        return -1;
    }
    if (exists("sdmc:/kaihen/layeredfs/disabled")) say("NOTE: sdmc:/kaihen/layeredfs/disabled is there: kaiHEN won't serve the game\n");
    mkdir("sdmc:/kaihen", 0777);
    mkdir(CONTENTS, 0777);
    int kept = 0;
    if (exists(at)) {  // (the donor's own mods, set aside while the game is in its place)
        snprintf(to, sizeof to, "%s.kept", at);
        if (exists(to) || rename(at, to)) {
            say("%s is there (the donor's own mods) and can't be set aside: nothing moved\n", at);
            return -1;
        }
        kept = 1;
        say("the donor's own mods set aside: %s\n", to);
    }
    mkdir(at, 0777);
    FILE *f = fopen(STATE, "w");
    if (!f) {
        say("the state file can't be written: nothing moved\n");
        return -1;
    }
    fprintf(f, "%s %016llx %d\n", LFS_NAME, (unsigned long long)folder_of(donor), kept);
    fclose(f);
    snprintf(to, sizeof to, "%s/exefs", at);
    if (rename(HOME "/exefs", to)) {
        say("the game's code not moved to %s\n", to);
        put_back();
        return -1;
    }
    snprintf(from, sizeof from, HOME "/romfs.bin"), snprintf(to, sizeof to, "%s/romfs.bin", at);
    if (rename(from, to)) {
        say("the game's files not moved to %s\n", to);
        put_back();
        return -1;
    }
    say("the game's code and files are in %s\n", at);
    return 0;
}

int main(int argc, char **argv) {
    (void)argc, (void)argv;
    mkdir("sdmc:/nx2-relink", 0777);
    mkdir(HOME, 0777);
    log_file = fopen(HOME "/layered-log.txt", "w");
    say("%s (%016llx), a %s game, by kaiHEN's LayeredFS\n", LFS_NAME, (unsigned long long)LFS_TITLE, LFS_KIND == 2 ? "Switch 2" : "Switch");
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    padUpdate(&pad);
    const int only_back = (padGetButtons(&pad) & HidNpadButton_B) != 0;
    if (put_back() < 0) {
        say("what an earlier start moved couldn't all be put back: nothing more is done\n");
        goto end;
    }
    if (only_back) {
        say("B held: only put back\n");
        goto end;
    }
    u64 self = 0;
    const u64 donor = pick(&self);
    if (!donor) {
        say("no installed title of this game's kind to start it in place of: nothing done\n");
        goto end;
    }
    say("the donor: %016llx%s\n", (unsigned long long)donor, folder_of(donor) == folder_of(LFS_TITLE) ? " (the game itself)" : "");
    if (folder_of(donor) != folder_of(LFS_TITLE)) back_up_saves(donor);
    if (move_in(donor) < 0) goto end;
    // started: the title this was started over, again (its program restarted), or another
    Result rc;
    if (folder_of(donor) == folder_of(self)) {
        rc = appletRestartProgram(NULL, 0);
        say("the program restarted (the same title): %x\n", rc);
        if (R_FAILED(rc)) rc = appletRequestLaunchApplication(donor, NULL), say("  asked to start it instead: %x\n", rc);
    } else {
        rc = appletRequestLaunchApplication(donor, NULL);
        say("asked the system to start %016llx: %x\n", (unsigned long long)donor, rc);
    }
    if (R_FAILED(rc)) {
        say("not started: the game stays in the donor's place; start the donor from HOME (without R), or start this again with B "
            "held to put things back\n");
        goto end;
    }
    say("done: this program ends, the system starts the donor\n");
    if (log_file) fclose(log_file);
    svcExitProcess();
end:
    if (log_file) fclose(log_file);
    return 0;
}
