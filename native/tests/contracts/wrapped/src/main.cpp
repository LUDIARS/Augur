#include "geo/shape.hpp"

#include <iostream>

int main() {
  std::cout << geo::area(2, 3) << " " << geo::area(-1, 2) << "\n";
  return 0;
}
