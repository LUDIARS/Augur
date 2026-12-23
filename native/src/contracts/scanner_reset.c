// tree-sitter 0.25.10 は scanner の状態を (NULL, 0) で消す。C++ 文法 0.20.5 は長さが 0 でも
// その番地を memcpy に渡すので、この 1 つの場合だけ番地を用意する (cmake/tree-sitter.cmake)。
void augur_cpp_scanner_deserialize(void* payload, const char* data, unsigned length);
void tree_sitter_cpp_external_scanner_deserialize(void* payload, const char* data, unsigned length);

void tree_sitter_cpp_external_scanner_deserialize(void* payload, const char* data,
                                                  unsigned length) {
    static const char empty = 0;
    augur_cpp_scanner_deserialize(payload, !data && length == 0 ? &empty : data, length);
}
