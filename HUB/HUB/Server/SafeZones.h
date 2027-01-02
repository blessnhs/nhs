#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

// =====================================================================
// 자녀 안심앱: 위치로 안심 구역 출입을 판단한다. DB 와 네트워크를 쓰지 않는 계산만 둔다.
// =====================================================================
namespace SafeZones
{
	constexpr double MaxUsableAccuracy = 200;	// 오차가 이보다 크면 판단하지 않고 다음 위치를 기다린다 (미터)
	constexpr double LeaveMargin = 50;			// 나갔다고 보려면 경계에서 적어도 이만큼 벗어나야 한다 (미터)

	struct Event
	{
		std::string zoneName;
		bool entered = false;
	};

	/** @brief 두 지점 사이의 거리(미터) */
	inline double Distance(double lat1, double lng1, double lat2, double lng2)
	{
		constexpr double EarthRadius = 6371000;
		constexpr double Radian = 3.14159265358979323846 / 180;
		const double a = std::pow(std::sin((lat2 - lat1) * Radian / 2), 2) +
			std::cos(lat1 * Radian) * std::cos(lat2 * Radian) * std::pow(std::sin((lng2 - lng1) * Radian / 2), 2);
		return 2 * EarthRadius * std::asin((std::min)(1.0, std::sqrt(a)));
	}

	/**
	 * @brief 새 위치로 구역마다 안인지 밖인지 다시 판단하고, 바뀐 것을 돌려줍니다.
	 * 위치가 흔들려 경계에서 알림이 반복되지 않도록, 들어올 때보다 나갈 때를 엄격하게 봅니다.
	 * 처음 판단하는 구역은 알리지 않고 상태만 기억합니다.
	 *
	 * @param states 구역 상태. 새 상태로 바뀌고, 없어진 구역은 빠집니다.
	 */
	template<class Zone, class States>
	std::vector<Event> Update(const std::vector<Zone>& zones, double latitude, double longitude, double accuracy, States& states)
	{
		std::vector<Event> events;
		States next;
		for (const Zone& zone : zones)
		{
			const auto before = states.find(zone.id);
			const bool known = before != states.end();
			if (accuracy > MaxUsableAccuracy)
			{
				if (known)
					next[zone.id] = before->second;
				continue;
			}

			const double distance = Distance(latitude, longitude, zone.latitude, zone.longitude);
			const double limit = known && before->second ? zone.radius + (std::max)(accuracy, LeaveMargin) : zone.radius;
			const bool inside = distance <= limit;
			next[zone.id] = inside;
			if (known && before->second != inside)
			{
				Event event;
				event.zoneName = zone.name;
				event.entered = inside;
				events.push_back(event);
			}
		}
		states.swap(next);
		return events;
	}
}
