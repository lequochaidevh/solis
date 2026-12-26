#include <gtest/gtest.h>
#include <string>

#include "core/solis_c.h"

TEST(CAbiTest, ParseLaunchNullReturnsErrorBuffer) {
    char              err_buf[256] = {0};
    solis_pipeline_t* pipe         = solis_c_pipeline_parse_launch(nullptr, err_buf, sizeof(err_buf));
    EXPECT_EQ(pipe, nullptr);
    EXPECT_STREQ(err_buf, "pipeline_desc is null");
}

TEST(CAbiTest, ParseLaunchAndMermaidExport) {
    char              err_buf[512] = {0};
    solis_pipeline_t* pipe =
        solis_c_pipeline_parse_launch("identity name=id0 ! identity name=id1", err_buf, sizeof(err_buf));
    if (!pipe) {
        GTEST_SKIP() << "Plugin not loaded in default search path: " << err_buf;
    }

    char* mermaid = solis_c_pipeline_to_mermaid(pipe, "LR", 1);
    ASSERT_NE(mermaid, nullptr);
    std::string diagram(mermaid);
    EXPECT_NE(diagram.find("id0"), std::string::npos);
    EXPECT_NE(diagram.find("id1"), std::string::npos);

    solis_c_string_free(mermaid);
    solis_c_pipeline_destroy(pipe);
}
