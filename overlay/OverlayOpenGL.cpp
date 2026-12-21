#ifdef ASI_OVERLAY
// Build the backend here so a lost context can release its CPU data without deleting
// unrelated objects by name in the replacement context.
#include "backends/imgui_impl_opengl3.cpp"

namespace asi_overlay
{
    void AbandonOpenGL()
    {
        auto& io = ImGui::GetIO();
        IM_DELETE(ImGui_ImplOpenGL3_GetBackendData());
        io.BackendRendererUserData = nullptr;
        io.BackendRendererName = nullptr;
        ImGui::GetPlatformIO().ClearRendererHandlers();
        ImGui_ImplOpenGL3_ShutdownLoader();
    }
}
#endif
