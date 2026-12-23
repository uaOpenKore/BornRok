// The built-in bot's window in the game (S. 23.12): Ctrl+B. bot/BotWindow does the work.
#include "app/Application.hpp"
#include "bot/BotWindow.hpp"
#include "game/GameScene.hpp"
#include "platform/FileSystem.hpp"

namespace uaro {

void GameScene::toggleBotWindow(Application& app) {
    (void)app;
    if (bot_.isOpen()) bot_.close();
    else bot_.open(fs::data_dir());
}

void GameScene::drawBotWindow(Application& app, InputState& uin, float x, float y, float w, float h) {
    std::string folder;
    if (fs::take_folder(folder)) bot_.folderPicked(folder);
    if (fs::has_folder_dialog()) bot_.askFolder = [] { fs::ask_folder(); };
    bot_.draw({app.sprites(), app.font(), uin, time_, app.language()}, x, y, w, h);
}

}  // namespace uaro
