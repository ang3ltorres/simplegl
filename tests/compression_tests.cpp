#include <simplegl/compression.hpp>

#include <algorithm>
#include <random>

int main()
{
    using namespace simplegl;
    if (!compress_block({}).empty() || !decompress_block({},{})) return 1;
    std::mt19937 random(7);
    for (unsigned n : {1, 50, 65536, 200000}) {
        std::vector<std::byte> data(n), result(n+1);
        for (bool randomize : {false,true}) {
            if (randomize) for (auto& v : data) v = std::byte(random() & 255);
            const auto compressed = compress_block(data);
            auto out = std::span{result}.first(n);
            if (!decompress_block(compressed,out) || !std::ranges::equal(data,out) ||
                decompress_block(compressed,result) || decompress_block(compressed,out.first(n-1)) ||
                decompress_block(std::span{compressed}.first(compressed.size()-1),out))
                return 1;
        }
    }
}
