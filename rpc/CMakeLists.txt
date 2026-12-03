# Protobuf RPC layer (mirrors rpc/pbrpc.pro). Uses protobuf generic services.
add_library(pbrpc STATIC
    pbhelper.h
    pbqtio.h
    pbrpcchannel.h
    pbrpccommon.h
    pbrpccontroller.h
    rpcconn.h
    rpcmsglimit.h
    rpcserver.h
    sharedprotobufmessage.h
    pbrpcchannel.cpp
    rpcconn.cpp
    rpcserver.cpp
)
target_compile_definitions(pbrpc PRIVATE HAVE_REMOTE)
target_include_directories(pbrpc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(pbrpc PUBLIC protobuf::libprotobuf Qt6::Network)
