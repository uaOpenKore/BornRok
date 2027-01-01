// The heads of the towns' street lamps, measured on the models themselves.
#include "world/TownLamps.hpp"

#include <algorithm>

#include "resource/Cp949.hpp"

namespace uaro {
namespace {

struct Row {
    const char* model;  // as the map names it: CP949, lower case
    int heads;
    LampHead head[3];
};
constexpr Row kRows[] = {
    {"\xc7\xc1\xb7\xd0\xc5\xd7\xb6\xf3\\\xc8\xd6\xc0\xe5\xb0\xa1\xb7\xce\xb5\xee.rsm", 1, {{0.1f, -52.5f, 0.0f, 2.9f}}},  // 프론테라\휘장가로등: Prontera's with the banners
    {"\xbf\xdc\xba\xce\xbc\xd2\xc7\xb0\\\xb0\xa1\xb7\xce\xb5\xee" "01.rsm", 3, {{-0.1f, -35.7f, 0.0f, 2.1f}, {-7.0f, -30.0f, 0.0f, 2.1f}, {7.0f, -30.0f, 0.0f, 2.1f}}},  // 외부소품\가로등01: the three-armed one of most towns
    {"\xbe\xc6\xc0\xce\xba\xea\xb7\xce\xc5\xa9\\\xb0\xa1\xb7\xce\xb5\xee.rsm", 1, {{0.0f, -20.7f, -2.5f, 2.6f}}},  // 아인브로크\가로등: Einbroch
    {"\xc7\xd8\xba\xaf\xb8\xb6\xc0\xbb\\\xc7\xd8\xba\xaf\xb0\xa1_\xb5\xee" "1.rsm", 1, {{0.0f, -2.4f, 0.0f, 2.1f}}},  // 해변마을\해변가_등1: Jawaii, Amatsu: the paper ones on a rope
    {"\xc0\xaf\xb3\xeb\xc3\xdf\xb0\xa1\\\xc0\xaf\xb3\xeb_\xb0\xa1\xb7\xce\xb5\xee.rsm", 1, {{0.0f, -30.5f, -9.3f, 2.6f}}},  // 유노추가\유노_가로등: Juno
    {"\xc8\xd6\xb0\xd6\\\xc8\xd6\xb0\xd6_\xb0\xa1\xb7\xce\xb5\xee" "01.rsm", 1, {{-1.6f, -16.8f, -0.2f, 1.3f}}},  // 휘겔\휘겔_가로등01: Hugel
    {"\xc5\xa9\xb8\xae\xbd\xba\xb8\xb6\xbd\xba\xb8\xb6\xc0\xbb\\xmas_\xb0\xa1\xb7\xce\xb5\xee.rsm", 1, {{-6.0f, -25.6f, 0.0f, 2.2f}}},  // 크리스마스마을\xmas_가로등: Lutie
    {"\xb6\xf3\xc7\xef\\\xb0\xa1\xb7\xce\xb5\xee" "02.rsm", 2, {{-4.1f, -16.7f, 0.0f, 1.4f}, {4.1f, -16.7f, 0.0f, 1.4f}}},  // 라헬\가로등02: Rachel
    {"\xb6\xf3\xc7\xef\\\xb0\xa1\xb7\xce\xb5\xee.rsm", 2, {{-9.2f, -23.7f, 0.0f, 2.6f}, {9.3f, -12.8f, 0.0f, 2.8f}}},  // 라헬\가로등: Rachel, the arch
    {"\xb6\xf3\xc7\xef\\\xb5\xd5\xb1\xd9\xb5\xee.rsm", 2, {{-12.7f, -1.8f, -4.0f, 1.9f}, {12.7f, -1.8f, -4.0f, 1.9f}}},  // 라헬\둥근등: Rachel, a pair on a chain
    {"\xb6\xf3\xc7\xef\\\xbf\xdc\xba\xce\xb5\xee.rsm", 1, {{0.0f, -2.6f, 0.0f, 1.3f}}},  // 라헬\외부등: Rachel, one on a chain
    {"\xbe\xc6\xc0\xce\xba\xea\xb7\xce\xc5\xa9\\\xb0\xe6\xba\xb8\xb5\xee.rsm", 1, {{0.0f, -3.5f, 0.0f, 1.6f}}},  // 아인브로크\경보등: Einbroch, on a wall
    {"\xbe\xc6\xc0\xce\xba\xea\xb7\xce\xc5\xa9\\\xb5\xee" "01.rsm", 1, {{0.0f, -3.9f, 0.0f, 1.2f}}},  // 아인브로크\등01: Einbech
    {"\xbe\xc6\xc0\xce\xba\xea\xb7\xce\xc5\xa9\\\xb5\xee" "02.rsm", 1, {{0.0f, -1.7f, 0.0f, 2.0f}}},  // 아인브로크\등02: the mines
    {"\xb8\xae\xc8\xf7\xc5\xb8\xb8\xa3\xc1\xa8\\\xb0\xa1\xb7\xce\xb5\xee" "01.rsm", 1, {{4.8f, -25.0f, 0.0f, 2.0f}}},  // 리히타르젠\가로등01: Lighthalzen
    {"\xb8\xae\xc8\xf7\xc5\xb8\xb8\xa3\xc1\xa8\\\xb0\xa1\xb7\xce\xb5\xee" "02.rsm", 1, {{-0.1f, -25.9f, 0.0f, 2.2f}}},  // 리히타르젠\가로등02
    {"\xb8\xae\xc8\xf7\xc5\xb8\xb8\xa3\xc1\xa8\\\xb0\xa1\xb7\xce\xb5\xee" "03.rsm", 1, {{4.8f, -25.0f, 0.0f, 2.0f}}},  // 리히타르젠\가로등03
    {"\xb8\xae\xc8\xf7\xc5\xb8\xb8\xa3\xc1\xa8\\\xb0\xa1\xb7\xce\xb5\xee" "04.rsm", 2, {{-9.3f, -25.0f, 0.0f, 2.0f}, {9.3f, -25.0f, 0.0f, 2.0f}}},  // 리히타르젠\가로등04
    {"\xb8\xae\xc8\xf7\xc5\xb8\xb8\xa3\xc1\xa8\\\xb0\xa1\xb7\xce\xb5\xee" "05.rsm", 2, {{-9.3f, -25.0f, 0.0f, 2.0f}, {9.3f, -25.0f, 0.0f, 2.0f}}},  // 리히타르젠\가로등05
    {"\xb4\xeb\xb8\xb8\\\xb4\xeb\xb8\xb8_\xb5\xee.rsm", 1, {{3.4f, -51.0f, 0.0f, 18.0f}}},  // 대만\대만_등: Gonryun
    {"\xb4\xeb\xb8\xb8\\\xb4\xeb\xb8\xb8_\xc3\xd0\xba\xd2.rsm", 1, {{0.0f, -10.2f, 0.0f, 0.6f}}},  // 대만\대만_촛불: a torch of Gonryun, Louyang
    {"\xc8\xe6\xb8\xb6\xb9\xfd\xbb\xe7\xb9\xe6\\\xb8\xb6\xb9\xfd\xb9\xe6_\xb5\xee\xba\xd2" "1.rsm", 1, {{0.0f, -8.0f, 0.0f, 3.0f}}},  // 흑마법사방\마법방_등불1
    {"\xc1\xdf\xb1\xb9\\\xc1\xdf\xb1\xb9-\xb5\xee.rsm", 1, {{0.0f, -6.4f, 0.0f, 6.0f}}},  // 중국\중국-등: Louyang
    {"\xb3\xbb\xba\xce\xbc\xd2\xc7\xb0\\\xbd\xc7\xb3\xbb\xb5\xee" "3.rsm", 1, {{0.0f, -1.3f, 0.0f, 0.9f}}},  // 내부소품\실내등3: Izlude
    {"\xb3\xbb\xba\xce\xbc\xd2\xc7\xb0\\\xbd\xc7\xb3\xbb\xb5\xee" "6.rsm", 1, {{0.0f, -2.3f, 0.0f, 1.8f}}},  // 내부소품\실내등6: Izlude
    {"\xbf\xdc\xba\xce\xbc\xd2\xc7\xb0\\\xba\xae\xb0\xa1\xb7\xce\xb5\xee.rsm", 1, {{-4.8f, -2.6f, 0.0f, 2.0f}}},  // 외부소품\벽가로등: Al De Baran, on a wall
    {"bifrost\\\xba\xae\xb2\xc9\xb5\xee" "01.rsm", 1, {{4.1f, -1.5f, 0.0f, 2.5f}}},  // bifrost\벽꽃등01: Mora, a flower
    {"bifrost\\\xba\xae\xb2\xc9\xb5\xee" "02.rsm", 1, {{3.4f, -3.0f, 0.0f, 2.5f}}},  // bifrost\벽꽃등02: Mora
    {"dicastes\\\xb0\xa1\xb7\xce\xb5\xee.rsm", 2, {{-7.4f, -30.6f, 0.0f, 1.4f}, {6.7f, -28.7f, 0.0f, 1.4f}}},  // dicastes\가로등: El Dicastes
    {"eclage\\\xb3\xaa\xb9\xab\xb0\xa1\xb7\xce\xb5\xee" "01.rsm", 1, {{0.0f, -56.8f, 0.0f, 1.9f}}},  // eclage\나무가로등01: Eclage
    {"malaya\\\xb0\xa1\xb7\xce\xb5\xee.rsm", 2, {{-3.7f, -38.0f, 0.0f, 2.3f}, {4.1f, -28.4f, 0.0f, 1.2f}}},  // malaya\가로등: Port Malaya
    {"manuk\\\xb0\xa1\xb7\xce\xb5\xee" "01.rsm", 2, {{2.1f, -34.5f, 0.0f, 2.7f}, {-5.1f, -27.5f, 0.0f, 1.0f}}},  // manuk\가로등01: Manuk
};

const Row* find(const std::string& name) {
    const auto it = std::find_if(std::begin(kRows), std::end(kRows), [&](const Row& r) { return name == r.model; });
    return it == std::end(kRows) ? nullptr : &*it;
}

}  // namespace

std::span<const LampHead> lampHeads(std::string model) {
    for (char& c : model) c = c == '/' ? '\\' : c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    const Row* r = find(model);
    if (!r && std::any_of(model.begin(), model.end(), [](char c) { return (c & 0x80) != 0; }))
        r = find(utf8ToCp949Portable(model));  // a pack with UTF-8 names
    return r ? std::span<const LampHead>(r->head, static_cast<usize>(r->heads)) : std::span<const LampHead>();
}

}  // namespace uaro
