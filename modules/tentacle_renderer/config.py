def can_build(env, platform):
    # It draws with RenderingDevice, which the web platform does not have.
    return env["rendering_device"]


def configure(env):
    pass
