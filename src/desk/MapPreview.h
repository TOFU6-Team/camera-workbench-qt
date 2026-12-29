#pragma once
class Store;
class QWidget;
struct Profile;

namespace maps {
void showPreview(QWidget *owner, Store &store, Profile profile);
}
