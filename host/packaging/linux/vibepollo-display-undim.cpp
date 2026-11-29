// Phase Desk Host: lift KDE's idle dim from every lit output when a client connects.
//
// KWin keeps the idle dim as each output's dimming factor, separate from the brightness
// the user chose. The power manager normally lifts it on user activity, but it can lose
// track of a dim it applied (an output replaced while dimmed, a wake from sleep), and the
// dim then stays for the whole session. Setting the dimming factor back to 1 removes only
// that dim; the user's brightness is never touched. Outputs that are not dimmed are left
// alone, so nothing is sent when there is nothing to undo.
//
// Runs in the user's session (started by vibepollo-display-power wake). Exit 0: nothing
// to do or undimmed; 1: the desktop's screen configuration could not be read or applied.
#include <QGuiApplication>
#include <KScreen/Config>
#include <KScreen/GetConfigOperation>
#include <KScreen/Output>
#include <KScreen/SetConfigOperation>
#include <cstdio>

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  auto *query = new KScreen::GetConfigOperation();
  if (!query->exec() || !query->config()) {
    std::fputs("vibepollo-display-undim: could not read the screen configuration\n", stderr);
    return 1;
  }
  const KScreen::ConfigPtr config = query->config();
  bool changed = false;
  for (const KScreen::OutputPtr &output : config->outputs()) {
    if (!output->isEnabled() || output->dimming() >= 0.999) continue;
    std::fprintf(stderr, "vibepollo-display-undim: %s dimming %.3f -> 1\n", qPrintable(output->name()), output->dimming());
    output->setDimming(1.0);
    changed = true;
  }
  std::fprintf(stderr, "vibepollo-display-undim: %d outputs checked, %s\n", int(config->outputs().size()),
               changed ? "undimming" : "none dimmed");
  if (!changed) return 0;
  auto *apply = new KScreen::SetConfigOperation(config);
  if (!apply->exec()) {
    std::fputs("vibepollo-display-undim: could not apply the screen configuration\n", stderr);
    return 1;
  }
  return 0;
}
