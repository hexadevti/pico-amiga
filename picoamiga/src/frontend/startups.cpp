// startups.cpp -- see startups.h. Ported from pico-mac's, with the Amiga's machine: a Kickstart,
// two floppy drives and a hard disk image.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <dirent.h>
#include <algorithm>
#include "startups.h"
#include "settings.h"
#include "../hal/hal.h"

namespace {

struct Data {
  std::string name, kick, df0, df1, hdf, snapdir;
};

Startup s_active;              // path "" = none
Data s_data;                   // the active one's name and snapshot folder

std::string dirPath() { return sdPath("picoamiga/startups"); }

bool exists(const std::string &p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0;
}

std::string fileOf(const std::string &path) {
  const size_t s = path.find_last_of('/');
  return s == std::string::npos ? path : path.substr(s + 1);
}

bool readData(const std::string &path, Data &d) {
  FILE *f = fopen(path.c_str(), "r");
  if (!f) return false;
  char line[400];
  while (fgets(line, sizeof line, f)) {
    char *eq = strchr(line, '=');
    if (!eq) continue;
    *eq = 0;
    char *v = eq + 1;
    v[strcspn(v, "\r\n")] = 0;
    if (!strcmp(line, "name")) d.name = v;
    else if (!strcmp(line, "kickstart")) d.kick = v;
    else if (!strcmp(line, "df0")) d.df0 = v;
    else if (!strcmp(line, "df1")) d.df1 = v;
    else if (!strcmp(line, "hdf")) d.hdf = v;
    else if (!strcmp(line, "snapdir")) d.snapdir = v;
  }
  fclose(f);
  if (d.name.empty()) d.name = fileOf(path);
  if (d.kick.empty()) d.kick = "picoamiga/kick13.rom";
  return true;
}

bool writeData(const std::string &path, const Data &d) {
  makeDirs(dirPath());
  FILE *f = fopen(path.c_str(), "w");
  if (!f) { hal_log("startups: cannot write %s", path.c_str()); return false; }
  fprintf(f, "name=%s\nkickstart=%s\ndf0=%s\ndf1=%s\nhdf=%s\nsnapdir=%s\n", d.name.c_str(), d.kick.c_str(),
          d.df0.c_str(), d.df1.c_str(), d.hdf.c_str(), d.snapdir.c_str());
  fclose(f);
  return true;
}

// g_settings -> d (the machine's part; name and snapdir stay).
void capture(Data &d) {
  d.kick = g_settings.kickstart;
  d.df0 = g_settings.df0;
  d.df1 = g_settings.df1;
  d.hdf = g_settings.hdf;
}

// The first free startN.cfg.
std::string freePath(int *num) {
  for (int i = 1; i < 10000; i++) {
    const std::string p = dirPath() + "/start" + std::to_string(i) + ".cfg";
    if (!exists(p)) { if (num) *num = i; return p; }
  }
  return "";
}

// A card without startups gets one, so the home menu always has a machine to start.
void migrate() {
  int num = 0;
  const std::string p = freePath(&num);
  if (p.empty()) return;
  Data d;
  capture(d);
  d.name = "Amiga 500";
  d.snapdir = "snapshots/start" + std::to_string(num);
  if (writeData(p, d)) g_settings.startup = fileOf(p);
}

}  // namespace

std::vector<Startup> startups_list() {
  std::vector<Startup> v;
  for (int pass = 0; pass < 2 && v.empty(); pass++) {
    if (pass) migrate();
    if (DIR *dir = opendir(dirPath().c_str())) {
      while (dirent *e = readdir(dir)) {
        const std::string f = e->d_name;
        if (f.size() < 5 || strcasecmp(f.c_str() + f.size() - 4, ".cfg")) continue;
        Data d;
        const std::string p = dirPath() + "/" + f;
        if (readData(p, d)) v.push_back({ p, f, d.name });
      }
      closedir(dir);
    }
  }
  std::sort(v.begin(), v.end(), [](const Startup &a, const Startup &b) {
    const int c = strcasecmp(a.name.c_str(), b.name.c_str());
    return c ? c < 0 : a.file < b.file;
  });
  return v;
}

std::string startup_summary(const std::string &path) {
  Data d;
  if (!readData(path, d)) return "";
  std::string s = d.df0.empty() ? std::string() : fileOf(d.df0);
  if (!d.df1.empty()) s += (s.empty() ? "" : " + ") + fileOf(d.df1);
  if (!d.hdf.empty()) s += (s.empty() ? "HD " : " + HD ") + fileOf(d.hdf);
  return s.empty() ? std::string("No disk") : s;
}

bool startup_open(const std::string &path) {
  Data d;
  if (!readData(path, d)) return false;
  startup_close();
  s_active = { path, fileOf(path), d.name };
  s_data = d;
  g_settings.kickstart = d.kick;
  g_settings.df0 = d.df0;
  g_settings.df1 = d.df1;
  g_settings.hdf = d.hdf;
  g_settings.startup = s_active.file;
  settingsSave();
  return true;
}

void startup_close() { s_active = Startup(); }

const char *startup_name() { return s_active.path.empty() ? "" : s_data.name.c_str(); }

std::string startup_snapdir() {
  // A startup without a folder of its own (written by hand) gets one after its file's name.
  std::string rel = s_data.snapdir;
  if (s_active.path.empty()) rel = "snapshots/default";
  else if (rel.empty()) rel = "snapshots/" + s_active.file.substr(0, s_active.file.size() - 4);
  return sdPath(("picoamiga/" + rel).c_str());
}

void startup_save_active() {
  if (s_active.path.empty()) return;
  capture(s_data);
  writeData(s_active.path, s_data);
}

std::string startup_create(const std::string &name) {
  int num = 0;
  const std::string p = freePath(&num);
  if (p.empty()) return "";
  Data d;
  d.kick = g_settings.kickstart;     // the Kickstart is usually the same one for all of them
  d.name = name;
  d.snapdir = "snapshots/start" + std::to_string(num);
  return writeData(p, d) ? p : "";
}

bool startup_rename(const std::string &name) {
  if (s_active.path.empty()) return false;
  s_data.name = s_active.name = name;
  capture(s_data);
  return writeData(s_active.path, s_data);
}

bool startup_delete() {
  if (s_active.path.empty()) return false;
  const bool ok = remove(s_active.path.c_str()) == 0;
  if (ok) {
    if (g_settings.startup == s_active.file) g_settings.startup.clear();
    startup_close();
  }
  return ok;
}
