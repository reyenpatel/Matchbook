// Explicit instantiations: compile every book configuration once inside the
// library, so template errors (and clang-tidy findings) surface here.
#include "matchbook/order_book.hpp"

#include "matchbook/matching_engine.hpp"

namespace matchbook {

template class OrderBook<BaselineConfig>;
template class MatchingEngine<BaselineConfig>;
template class OrderBook<LadderConfig>;
template class MatchingEngine<LadderConfig>;
template class OrderBook<PooledConfig>;
template class MatchingEngine<PooledConfig>;
template class OrderBook<FastConfig>;
template class MatchingEngine<FastConfig>;

}  // namespace matchbook
