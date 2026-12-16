#include "Rorno.h"
#include "AppController.hpp"
#include <iostream>

int main() {
    rorno::v2_4pc::core::AppController::load_credentials();
    rorno::v2_4pc::core::AppController::search("", 0);

    if (!rorno::v2_4pc::core::AppController::last_error().empty()) {
        std::cerr << rorno::v2_4pc::core::AppController::last_error() << '\n';
        return 1;
    }

    std::cout << "Posts loaded: " << rorno::v2_4pc::core::AppController::posts().size() << '\n';
    return 0;
}