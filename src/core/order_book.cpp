// Explicit instantiations: compile every book configuration once inside the
// library, so template errors (and clang-tidy findings) surface here.
#include "matchbook/order_book.hpp"

namespace matchbook {

template class OrderBook<BaselineConfig>;

}  // namespace matchbook
