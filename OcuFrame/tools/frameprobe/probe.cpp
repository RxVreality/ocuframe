// Ask the active OpenXR runtime which controller binding paths it accepts, without a headset.
// Uses XR_MND_headless so the instance can be created while the headset is off.
//
// usage: frameprobe.exe   (set XR_RUNTIME_JSON to pick the runtime)

#include <openxr/openxr.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(x) do { XrResult r_ = (x); if (XR_FAILED(r_)) { printf("%s failed: %d\n", #x, r_); return 1; } } while (0)

struct Probe
{
	const char* path;
	XrActionType type;
};

static const char* TypeName(XrActionType type)
{
	switch (type)
	{
	case XR_ACTION_TYPE_BOOLEAN_INPUT: return "bool";
	case XR_ACTION_TYPE_FLOAT_INPUT: return "float";
	case XR_ACTION_TYPE_VECTOR2F_INPUT: return "vec2";
	case XR_ACTION_TYPE_POSE_INPUT: return "pose";
	case XR_ACTION_TYPE_VIBRATION_OUTPUT: return "haptic";
	default: return "?";
	}
}

int main()
{
	uint32_t count = 0;
	CHECK(xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr));
	std::vector<XrExtensionProperties> props(count, { XR_TYPE_EXTENSION_PROPERTIES });
	CHECK(xrEnumerateInstanceExtensionProperties(nullptr, count, &count, props.data()));

	std::vector<const char*> enabled;
	for (const char* wanted : { "XR_MND_headless", "XR_VALVE_frame_controller_interaction" })
	{
		bool found = false;
		for (auto& p : props)
			found |= strcmp(p.extensionName, wanted) == 0;
		printf("extension %-40s %s\n", wanted, found ? "available" : "MISSING");
		if (found)
			enabled.push_back(wanted);
	}

	XrInstanceCreateInfo createInfo = { XR_TYPE_INSTANCE_CREATE_INFO };
	strcpy_s(createInfo.applicationInfo.applicationName, "OcuFrameProbe");
	strcpy_s(createInfo.applicationInfo.engineName, "OcuFrameProbe");
	createInfo.applicationInfo.apiVersion = XR_API_VERSION_1_0;
	createInfo.enabledExtensionCount = (uint32_t)enabled.size();
	createInfo.enabledExtensionNames = enabled.data();

	XrInstance instance;
	CHECK(xrCreateInstance(&createInfo, &instance));

	XrInstanceProperties instanceProps = { XR_TYPE_INSTANCE_PROPERTIES };
	CHECK(xrGetInstanceProperties(instance, &instanceProps));
	printf("runtime %s\n\n", instanceProps.runtimeName);

	XrPath hands[2];
	CHECK(xrStringToPath(instance, "/user/hand/left", &hands[0]));
	CHECK(xrStringToPath(instance, "/user/hand/right", &hands[1]));

	XrActionSetCreateInfo setInfo = { XR_TYPE_ACTION_SET_CREATE_INFO };
	strcpy_s(setInfo.actionSetName, "probe");
	strcpy_s(setInfo.localizedActionSetName, "Probe");
	XrActionSet actionSet;
	CHECK(xrCreateActionSet(instance, &setInfo, &actionSet));

	XrAction actions[XR_ACTION_TYPE_VIBRATION_OUTPUT + 1] = {};
	for (XrActionType type : { XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_FLOAT_INPUT, XR_ACTION_TYPE_VECTOR2F_INPUT,
		XR_ACTION_TYPE_POSE_INPUT, XR_ACTION_TYPE_VIBRATION_OUTPUT })
	{
		XrActionCreateInfo info = { XR_TYPE_ACTION_CREATE_INFO };
		info.actionType = type;
		info.countSubactionPaths = 2;
		info.subactionPaths = hands;
		sprintf_s(info.actionName, "a%d", (int)type);
		sprintf_s(info.localizedActionName, "Action %d", (int)type);
		CHECK(xrCreateAction(actionSet, &info, &actions[type]));
	}

	const char* profiles[] = {
		"/interaction_profiles/valve/frame_controller",
		"/interaction_profiles/valve/frame_controller_valve",
		"/interaction_profiles/valve/index_controller",
	};

	std::vector<Probe> probes;
	for (const char* hand : { "/user/hand/left", "/user/hand/right" })
	{
		std::string h = hand;
		for (const char* button : { "a", "b", "x", "y", "menu", "view", "system", "bumper", "shoulder",
			"dpad_up", "dpad_down", "dpad_left", "dpad_right", "thumbstick", "thumbrest", "trigger", "squeeze", "grip" })
		{
			for (const char* sub : { "click", "touch" })
				probes.push_back({ _strdup((h + "/input/" + button + "/" + sub).c_str()), XR_ACTION_TYPE_BOOLEAN_INPUT });
		}
		for (const char* analog : { "trigger/value", "squeeze/value", "grip/value", "squeeze/force" })
			probes.push_back({ _strdup((h + "/input/" + analog).c_str()), XR_ACTION_TYPE_FLOAT_INPUT });
		probes.push_back({ _strdup((h + "/input/thumbstick").c_str()), XR_ACTION_TYPE_VECTOR2F_INPUT });
		probes.push_back({ _strdup((h + "/input/aim/pose").c_str()), XR_ACTION_TYPE_POSE_INPUT });
		probes.push_back({ _strdup((h + "/input/grip/pose").c_str()), XR_ACTION_TYPE_POSE_INPUT });
		probes.push_back({ _strdup((h + "/output/haptic").c_str()), XR_ACTION_TYPE_VIBRATION_OUTPUT });
	}

	for (const char* profileName : profiles)
	{
		XrPath profile;
		if (XR_FAILED(xrStringToPath(instance, profileName, &profile)))
			continue;
		printf("== %s\n", profileName);

		int accepted = 0;
		for (const Probe& probe : probes)
		{
			XrActionSuggestedBinding binding = { actions[probe.type] };
			if (XR_FAILED(xrStringToPath(instance, probe.path, &binding.binding)))
				continue;

			XrInteractionProfileSuggestedBinding suggested = { XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
			suggested.interactionProfile = profile;
			suggested.countSuggestedBindings = 1;
			suggested.suggestedBindings = &binding;
			XrResult r = xrSuggestInteractionProfileBindings(instance, &suggested);
			if (XR_SUCCEEDED(r))
			{
				printf("  ok   %-6s %s\n", TypeName(probe.type), probe.path);
				accepted++;
			}
			else if (r != XR_ERROR_PATH_UNSUPPORTED)
			{
				printf("  err  %-6s %s (%d)\n", TypeName(probe.type), probe.path, r);
			}
		}
		printf("  %d of %zu paths accepted\n\n", accepted, probes.size());
	}

	xrDestroyInstance(instance);
	return 0;
}
