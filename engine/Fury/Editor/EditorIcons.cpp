#include "Fury/Editor/EditorIcons.h"

#if WITH_EDITOR

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ImGui/imgui_internal.h"

#include "Fury/Editor/EditorThemes.h"
#include "Fury/EnumUtil.h"
#include "Fury/RenderThread.h"
#include "Fury/Texture.h"

namespace fury
{
	namespace Editor
	{
		namespace Icons
		{
			namespace
			{
				constexpr float kIconScale = 1.25f;   // icon edge relative to the font size
				constexpr float kToolbarIconScale = 1.5f; // icon edge in toolbar buttons
				constexpr float kIconGap = 5.0f;     // icon-to-label gap inside buttons
				constexpr int kSupersample = 4;
				constexpr float kFlattenStep = 0.25f; // curve subdivision length, viewBox units
				constexpr float kPi = 3.14159265358979323846f;

				// ----- SVG ---------------------------------------------------

				struct Vec2
				{
					float x = 0.0f;
					float y = 0.0f;
				};

				struct Shape
				{
					std::vector<std::vector<Vec2>> subpaths;
					bool fill = false;
					bool stroke = false;
					float stroke_width = 1.0f;
				};

				struct Paint
				{
					bool fill = true;   // SVG defaults: black fill, no stroke
					bool stroke = false;
					float stroke_width = 1.0f;
				};

				struct ViewBox
				{
					Vec2 min;
					float size = 24.0f;
				};

				struct Attribute
				{
					std::string_view name;
					std::string_view value;
				};

				bool IsSpace(char c)
				{
					return c == ' ' || c == '\t' || c == '\r' || c == '\n';
				}

				bool IsDigit(char c)
				{
					return c >= '0' && c <= '9';
				}

				float Distance(Vec2 a, Vec2 b)
				{
					return std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
				}

				bool Same(Vec2 a, Vec2 b)
				{
					return a.x == b.x && a.y == b.y;
				}

				// Collects the attributes of the tag whose name ends at `p`.
				// Returns the position of the tag's closing '>'.
				const char* ParseAttributes(const char* p, std::vector<Attribute>& out)
				{
					for (;;)
					{
						while (IsSpace(*p)) ++p;
						if (*p == '>' || *p == '\0') return p;
						if (*p == '/')
						{
							++p;
							continue;
						}

						const char* name_begin = p;
						while (*p != '\0' && *p != '=' && *p != '>' && *p != '/' && !IsSpace(*p)) ++p;
						const std::string_view name(name_begin, static_cast<size_t>(p - name_begin));
						while (IsSpace(*p)) ++p;

						std::string_view value;
						if (*p == '=')
						{
							++p;
							while (IsSpace(*p)) ++p;
							if (*p == '"' || *p == '\'')
							{
								const char quote = *p++;
								const char* value_begin = p;
								while (*p != '\0' && *p != quote) ++p;
								value = std::string_view(value_begin, static_cast<size_t>(p - value_begin));
								if (*p == quote) ++p;
							}
						}
						out.push_back({name, value});
					}
				}

				const Attribute* FindAttribute(const std::vector<Attribute>& attributes, std::string_view name)
				{
					for (const Attribute& attribute : attributes)
						if (attribute.name == name) return &attribute;
					return nullptr;
				}

				// Locale-independent number scan; leaves `p` untouched on failure.
				bool ReadNumber(const char*& p, float& out)
				{
					const char* start = p;
					while (IsSpace(*p) || *p == ',') ++p;

					bool negative = false;
					if (*p == '-')
					{
						negative = true;
						++p;
					}
					else if (*p == '+')
					{
						++p;
					}

					double value = 0.0;
					bool digits = false;
					while (IsDigit(*p))
					{
						value = value * 10.0 + (*p++ - '0');
						digits = true;
					}
					if (*p == '.')
					{
						++p;
						double scale = 1.0;
						while (IsDigit(*p))
						{
							scale *= 10.0;
							value += (*p++ - '0') / scale;
							digits = true;
						}
					}
					if (!digits)
					{
						p = start;
						return false;
					}

					if (*p == 'e' || *p == 'E')
					{
						const char* exponent = p + 1;
						bool exponent_negative = false;
						if (*exponent == '-')
						{
							exponent_negative = true;
							++exponent;
						}
						else if (*exponent == '+')
						{
							++exponent;
						}
						int power = 0;
						while (IsDigit(*exponent)) power = power * 10 + (*exponent++ - '0');
						if (exponent != p + 1)
						{
							value *= std::pow(10.0, exponent_negative ? -power : power);
							p = exponent;
						}
					}

					out = static_cast<float>(negative ? -value : value);
					return true;
				}

				bool ReadFlag(const char*& p, bool& out)
				{
					while (IsSpace(*p) || *p == ',') ++p;
					if (*p != '0' && *p != '1') return false;
					out = *p++ == '1';
					return true;
				}

				bool ReadPoint(const char*& p, Vec2 origin, Vec2& out)
				{
					float x, y;
					if (!ReadNumber(p, x) || !ReadNumber(p, y)) return false;
					out = Vec2{origin.x + x, origin.y + y};
					return true;
				}

				// Appends an elliptical arc as a polyline; angles in radians.
				void AppendArc(std::vector<Vec2>& out, Vec2 center, float rx, float ry, float a0, float a1)
				{
					const float radius = std::max(rx, ry);
					const int steps = std::clamp(static_cast<int>(std::ceil(std::fabs(a1 - a0) * radius / kFlattenStep)), 1, 256);
					for (int i = 0; i <= steps; ++i)
					{
						const float angle = a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(steps);
						out.push_back(Vec2{center.x + rx * std::cos(angle), center.y + ry * std::sin(angle)});
					}
				}

				// Endpoint-to-center arc conversion (SVG 1.1 appendix F.6).
				void AppendSvgArc(std::vector<Vec2>& out, Vec2 from, float rx, float ry, float rotation_deg, bool large, bool sweep, Vec2 to)
				{
					rx = std::fabs(rx);
					ry = std::fabs(ry);
					if (rx == 0.0f || ry == 0.0f)
					{
						out.push_back(to);
						return;
					}

					const float phi = rotation_deg * kPi / 180.0f;
					const float cos_phi = std::cos(phi);
					const float sin_phi = std::sin(phi);
					const float dx = (from.x - to.x) * 0.5f;
					const float dy = (from.y - to.y) * 0.5f;
					const float x1 = cos_phi * dx + sin_phi * dy;
					const float y1 = -sin_phi * dx + cos_phi * dy;

					float rx2 = rx * rx;
					float ry2 = ry * ry;
					const float x1_2 = x1 * x1;
					const float y1_2 = y1 * y1;
					const float lambda = x1_2 / rx2 + y1_2 / ry2;
					if (lambda > 1.0f)
					{
						const float s = std::sqrt(lambda);
						rx *= s;
						ry *= s;
						rx2 = rx * rx;
						ry2 = ry * ry;
					}

					const float denominator = rx2 * y1_2 + ry2 * x1_2;
					float coef = denominator > 0.0f ? std::sqrt(std::max(0.0f, (rx2 * ry2 - denominator) / denominator)) : 0.0f;
					if (large == sweep) coef = -coef;
					const float cx1 = coef * rx * y1 / ry;
					const float cy1 = -coef * ry * x1 / rx;
					const Vec2 center{
						cos_phi * cx1 - sin_phi * cy1 + (from.x + to.x) * 0.5f,
						sin_phi * cx1 + cos_phi * cy1 + (from.y + to.y) * 0.5f};

					auto angle_between = [](float ux, float uy, float vx, float vy) {
						const float length = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
						float angle = std::acos(std::clamp((ux * vx + uy * vy) / length, -1.0f, 1.0f));
						if (ux * vy - uy * vx < 0.0f) angle = -angle;
						return angle;
					};
					const float start_x = (x1 - cx1) / rx;
					const float start_y = (y1 - cy1) / ry;
					const float theta = angle_between(1.0f, 0.0f, start_x, start_y);
					float delta = angle_between(start_x, start_y, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
					if (!sweep && delta > 0.0f) delta -= 2.0f * kPi;
					if (sweep && delta < 0.0f) delta += 2.0f * kPi;

					const int steps = std::clamp(static_cast<int>(std::ceil(std::fabs(delta) * std::max(rx, ry) / kFlattenStep)), 1, 256);
					for (int i = 1; i <= steps; ++i)
					{
						const float angle = theta + delta * static_cast<float>(i) / static_cast<float>(steps);
						const float px = rx * std::cos(angle);
						const float py = ry * std::sin(angle);
						out.push_back(Vec2{center.x + cos_phi * px - sin_phi * py, center.y + sin_phi * px + cos_phi * py});
					}
				}

				// Path-data consumer: flattens one <path> into closed or open polylines.
				struct PathBuilder
				{
					std::vector<std::vector<Vec2>>& subpaths;
					std::vector<Vec2>* current = nullptr;
					Vec2 pos;
					Vec2 start;
					Vec2 control;
					char last = '\0';

					void Open()
					{
						if (current != nullptr) return;
						subpaths.emplace_back();
						current = &subpaths.back();
						current->push_back(pos);
					}

					void MoveTo(Vec2 p)
					{
						subpaths.emplace_back();
						current = &subpaths.back();
						current->push_back(p);
						pos = start = control = p;
					}

					void LineTo(Vec2 p)
					{
						Open();
						current->push_back(p);
						pos = control = p;
					}

					void CubicTo(Vec2 a, Vec2 b, Vec2 c)
					{
						Open();
						const float length = Distance(pos, a) + Distance(a, b) + Distance(b, c);
						const int steps = std::clamp(static_cast<int>(std::ceil(length / kFlattenStep)), 1, 64);
						for (int i = 1; i <= steps; ++i)
						{
							const float t = static_cast<float>(i) / static_cast<float>(steps);
							const float u = 1.0f - t;
							current->push_back(Vec2{
								u * u * u * pos.x + 3.0f * u * u * t * a.x + 3.0f * u * t * t * b.x + t * t * t * c.x,
								u * u * u * pos.y + 3.0f * u * u * t * a.y + 3.0f * u * t * t * b.y + t * t * t * c.y});
						}
						pos = c;
						control = b;
					}

					void SmoothCubicTo(Vec2 b, Vec2 c)
					{
						const Vec2 a = (last == 'C' || last == 'S') ? Vec2{2.0f * pos.x - control.x, 2.0f * pos.y - control.y} : pos;
						CubicTo(a, b, c);
					}

					void QuadTo(Vec2 a, Vec2 b)
					{
						CubicTo(
							Vec2{pos.x + (a.x - pos.x) * 2.0f / 3.0f, pos.y + (a.y - pos.y) * 2.0f / 3.0f},
							Vec2{b.x + (a.x - b.x) * 2.0f / 3.0f, b.y + (a.y - b.y) * 2.0f / 3.0f},
							b);
						control = a;
					}

					void SmoothQuadTo(Vec2 b)
					{
						const Vec2 a = (last == 'Q' || last == 'T') ? Vec2{2.0f * pos.x - control.x, 2.0f * pos.y - control.y} : pos;
						QuadTo(a, b);
					}

					void ArcTo(float rx, float ry, float rotation, bool large, bool sweep, Vec2 end)
					{
						Open();
						AppendSvgArc(*current, pos, rx, ry, rotation, large, sweep, end);
						pos = control = end;
					}

					void Close()
					{
						if (current != nullptr && !Same(current->back(), start))
							current->push_back(start);
						pos = start;
						current = nullptr;
					}
				};

				void ParsePath(const char* p, std::vector<std::vector<Vec2>>& subpaths)
				{
					PathBuilder builder{subpaths};
					for (;;)
					{
						while (IsSpace(*p) || *p == ',') ++p;
						if (*p == '\0') break;

						char command = *p;
						if ((command >= 'a' && command <= 'z') || (command >= 'A' && command <= 'Z'))
						{
							++p;
						}
						else if (builder.last == 'M' || builder.last == 'm')
						{
							command = builder.last == 'M' ? 'L' : 'l';
						}
						else if (builder.last == '\0')
						{
							break;
						}
						else
						{
							command = builder.last;
						}

						const bool relative = command >= 'a' && command <= 'z';
						const char op = relative ? static_cast<char>(command - 'a' + 'A') : command;
						const Vec2 origin = relative ? builder.pos : Vec2{};

						Vec2 a, b, c;
						float rx, ry, rotation;
						bool large, sweep;
						switch (op)
						{
						case 'M':
							if (!ReadPoint(p, origin, a)) return;
							builder.MoveTo(a);
							break;
						case 'L':
							if (!ReadPoint(p, origin, a)) return;
							builder.LineTo(a);
							break;
						case 'H':
							if (!ReadNumber(p, a.x)) return;
							builder.LineTo(Vec2{origin.x + a.x, builder.pos.y});
							break;
						case 'V':
							if (!ReadNumber(p, a.y)) return;
							builder.LineTo(Vec2{builder.pos.x, origin.y + a.y});
							break;
						case 'C':
							if (!ReadPoint(p, origin, a) || !ReadPoint(p, origin, b) || !ReadPoint(p, origin, c)) return;
							builder.CubicTo(a, b, c);
							break;
						case 'S':
							if (!ReadPoint(p, origin, b) || !ReadPoint(p, origin, c)) return;
							builder.SmoothCubicTo(b, c);
							break;
						case 'Q':
							if (!ReadPoint(p, origin, a) || !ReadPoint(p, origin, b)) return;
							builder.QuadTo(a, b);
							break;
						case 'T':
							if (!ReadPoint(p, origin, b)) return;
							builder.SmoothQuadTo(b);
							break;
						case 'A':
							if (!ReadNumber(p, rx) || !ReadNumber(p, ry) || !ReadNumber(p, rotation) ||
								!ReadFlag(p, large) || !ReadFlag(p, sweep) || !ReadPoint(p, origin, a))
								return;
							builder.ArcTo(rx, ry, rotation, large, sweep, a);
							break;
						case 'Z':
							builder.Close();
							break;
						default:
							return;
						}
						builder.last = command;
					}
				}

				bool PaintEnabled(const std::vector<Attribute>& attributes, std::string_view name, bool fallback)
				{
					const Attribute* attribute = FindAttribute(attributes, name);
					if (attribute == nullptr) return fallback;
					return !attribute->value.empty() && attribute->value != "none";
				}

				float AttributeNumber(const std::vector<Attribute>& attributes, std::string_view name, float fallback)
				{
					const Attribute* attribute = FindAttribute(attributes, name);
					if (attribute == nullptr) return fallback;
					const char* p = attribute->value.data();
					float value = 0.0f;
					return ReadNumber(p, value) ? value : fallback;
				}

				// Reads the shapes of an Iconoir SVG: path, circle, ellipse,
				// rect, line, polyline and polygon, with paint inherited from
				// the root <svg> element.
				void ParseSvg(const char* svg, std::vector<Shape>& shapes, ViewBox& view)
				{
					Paint root;
					const char* p = svg;
					while ((p = std::strchr(p, '<')) != nullptr)
					{
						++p;
						const char* name_begin = p;
						while (*p != '\0' && *p != '/' && *p != '>' && !IsSpace(*p)) ++p;
						const std::string_view name(name_begin, static_cast<size_t>(p - name_begin));

						std::vector<Attribute> attributes;
						p = ParseAttributes(p, attributes);
						if (*p == '>') ++p;

						if (name == "svg")
						{
							root.fill = PaintEnabled(attributes, "fill", root.fill);
							root.stroke = PaintEnabled(attributes, "stroke", root.stroke);
							root.stroke_width = AttributeNumber(attributes, "stroke-width", root.stroke_width);
							if (const Attribute* view_box = FindAttribute(attributes, "viewBox"))
							{
								const char* q = view_box->value.data();
								float height = 0.0f;
								if (!ReadNumber(q, view.min.x) || !ReadNumber(q, view.min.y) ||
									!ReadNumber(q, view.size) || !ReadNumber(q, height))
									view = ViewBox{};
							}
							continue;
						}

						Shape shape;
						shape.fill = PaintEnabled(attributes, "fill", root.fill);
						shape.stroke = PaintEnabled(attributes, "stroke", root.stroke);
						shape.stroke_width = AttributeNumber(attributes, "stroke-width", root.stroke_width);

						if (name == "path")
						{
							const Attribute* data = FindAttribute(attributes, "d");
							if (data == nullptr) continue;
							const std::string path_data(data->value);
							ParsePath(path_data.c_str(), shape.subpaths);
						}
						else if (name == "circle" || name == "ellipse")
						{
							const Vec2 center{AttributeNumber(attributes, "cx", 0.0f), AttributeNumber(attributes, "cy", 0.0f)};
							const bool circle = name == "circle";
							const float rx = AttributeNumber(attributes, circle ? "r" : "rx", 0.0f);
							const float ry = circle ? rx : AttributeNumber(attributes, "ry", 0.0f);
							if (rx <= 0.0f || ry <= 0.0f) continue;
							shape.subpaths.emplace_back();
							AppendArc(shape.subpaths.back(), center, rx, ry, 0.0f, 2.0f * kPi);
						}
						else if (name == "rect")
						{
							const float x = AttributeNumber(attributes, "x", 0.0f);
							const float y = AttributeNumber(attributes, "y", 0.0f);
							const float width = AttributeNumber(attributes, "width", 0.0f);
							const float height = AttributeNumber(attributes, "height", 0.0f);
							if (width <= 0.0f || height <= 0.0f) continue;
							const float ry = std::min(AttributeNumber(attributes, "ry", AttributeNumber(attributes, "rx", 0.0f)), height * 0.5f);
							const float rx = std::min(AttributeNumber(attributes, "rx", ry), width * 0.5f);
							shape.subpaths.emplace_back();
							std::vector<Vec2>& points = shape.subpaths.back();
							points.push_back(Vec2{x + rx, y});
							AppendArc(points, Vec2{x + width - rx, y + ry}, rx, ry, -kPi * 0.5f, 0.0f);
							AppendArc(points, Vec2{x + width - rx, y + height - ry}, rx, ry, 0.0f, kPi * 0.5f);
							AppendArc(points, Vec2{x + rx, y + height - ry}, rx, ry, kPi * 0.5f, kPi);
							AppendArc(points, Vec2{x + rx, y + ry}, rx, ry, kPi, kPi * 1.5f);
							points.push_back(points.front());
						}
						else if (name == "line")
						{
							shape.subpaths.emplace_back();
							shape.subpaths.back().push_back(Vec2{AttributeNumber(attributes, "x1", 0.0f), AttributeNumber(attributes, "y1", 0.0f)});
							shape.subpaths.back().push_back(Vec2{AttributeNumber(attributes, "x2", 0.0f), AttributeNumber(attributes, "y2", 0.0f)});
						}
						else if (name == "polyline" || name == "polygon")
						{
							const Attribute* points = FindAttribute(attributes, "points");
							if (points == nullptr) continue;
							const std::string list(points->value);
							const char* q = list.c_str();
							shape.subpaths.emplace_back();
							Vec2 point;
							while (ReadPoint(q, Vec2{}, point))
								shape.subpaths.back().push_back(point);
							if (name == "polygon" && !shape.subpaths.back().empty())
								shape.subpaths.back().push_back(shape.subpaths.back().front());
						}
						else
						{
							continue;
						}

						if (!shape.subpaths.empty())
							shapes.push_back(std::move(shape));
					}
				}

				// ----- rasterizer -------------------------------------------

				// Round-capped, round-joined stroke of one polyline, by
				// distance to the segments. Pixel centers, analytic coverage.
				void StrokePolyline(const std::vector<Vec2>& points, Vec2 origin, float scale, int size, float half_width, std::vector<float>& coverage)
				{
					auto stamp = [&](Vec2 a, Vec2 b) {
						const float reach = half_width + 1.0f;
						const int x0 = std::max(0, static_cast<int>(std::floor(std::min(a.x, b.x) - reach)));
						const int y0 = std::max(0, static_cast<int>(std::floor(std::min(a.y, b.y) - reach)));
						const int x1 = std::min(size - 1, static_cast<int>(std::ceil(std::max(a.x, b.x) + reach)));
						const int y1 = std::min(size - 1, static_cast<int>(std::ceil(std::max(a.y, b.y) + reach)));
						const float dx = b.x - a.x;
						const float dy = b.y - a.y;
						const float length2 = dx * dx + dy * dy;
						for (int y = y0; y <= y1; ++y)
						{
							for (int x = x0; x <= x1; ++x)
							{
								const float px = x + 0.5f;
								const float py = y + 0.5f;
								float t = length2 > 0.0f ? ((px - a.x) * dx + (py - a.y) * dy) / length2 : 0.0f;
								t = std::clamp(t, 0.0f, 1.0f);
								const float ex = px - (a.x + t * dx);
								const float ey = py - (a.y + t * dy);
								const float value = std::clamp(half_width - std::sqrt(ex * ex + ey * ey) + 0.5f, 0.0f, 1.0f);
								float& target = coverage[static_cast<size_t>(y) * size + x];
								if (value > target) target = value;
							}
						}
					};

					if (points.size() == 1)
					{
						const Vec2 p{(points[0].x - origin.x) * scale, (points[0].y - origin.y) * scale};
						stamp(p, p);
						return;
					}
					for (size_t i = 1; i < points.size(); ++i)
					{
						const Vec2 a{(points[i - 1].x - origin.x) * scale, (points[i - 1].y - origin.y) * scale};
						const Vec2 b{(points[i].x - origin.x) * scale, (points[i].y - origin.y) * scale};
						stamp(a, b);
					}
				}

				// Non-zero winding fill of all subpaths, one scanline at a time.
				void FillSubpaths(const std::vector<std::vector<Vec2>>& subpaths, Vec2 origin, float scale, int size, std::vector<float>& coverage)
				{
					struct Crossing
					{
						float x;
						int winding;
					};
					std::vector<Crossing> crossings;
					for (int y = 0; y < size; ++y)
					{
						const float py = y + 0.5f;
						crossings.clear();
						for (const std::vector<Vec2>& points : subpaths)
						{
							for (size_t i = 1; i < points.size(); ++i)
							{
								const float ay = (points[i - 1].y - origin.y) * scale;
								const float by = (points[i].y - origin.y) * scale;
								if ((ay <= py) == (by <= py)) continue;
								const float ax = (points[i - 1].x - origin.x) * scale;
								const float bx = (points[i].x - origin.x) * scale;
								crossings.push_back({ax + (py - ay) / (by - ay) * (bx - ax), by > ay ? 1 : -1});
							}
						}
						std::sort(crossings.begin(), crossings.end(), [](const Crossing& a, const Crossing& b) { return a.x < b.x; });

						int winding = 0;
						for (size_t i = 0; i < crossings.size(); ++i)
						{
							const float from = i > 0 ? crossings[i - 1].x : 0.0f;
							if (winding != 0)
							{
								const int x0 = std::max(0, static_cast<int>(std::floor(from)));
								const int x1 = std::min(size - 1, static_cast<int>(std::ceil(crossings[i].x)));
								for (int x = x0; x <= x1; ++x)
								{
									const float px = static_cast<float>(x);
									const float value = std::clamp(std::min(crossings[i].x, px + 1.0f) - std::max(from, px), 0.0f, 1.0f);
									float& target = coverage[static_cast<size_t>(y) * size + x];
									if (value > target) target = value;
								}
							}
							winding += crossings[i].winding;
						}
					}
				}

				void Rasterize(const Shape& shape, const ViewBox& view, int size, std::vector<float>& coverage)
				{
					const float scale = static_cast<float>(size) / view.size;
					if (shape.fill)
						FillSubpaths(shape.subpaths, view.min, scale, size, coverage);
					if (shape.stroke)
					{
						const float half_width = std::max(0.5f, shape.stroke_width * 0.5f * scale);
						for (const std::vector<Vec2>& points : shape.subpaths)
							StrokePolyline(points, view.min, scale, size, half_width, coverage);
					}
				}

				// ----- atlas ------------------------------------------------

				struct Atlas
				{
					std::mutex mutex;
					bool requested = false;
					std::shared_ptr<Texture> texture; // published by the RHI job
					int cell = 0;
					int cols = 0;
					int rows = 0;
				};

				Atlas g_Atlas;

				// Rasterizes every icon at twice its display size and queues
				// the texture upload. Game thread.
				void BuildAtlas()
				{
					const int count = static_cast<int>(EIcon::Count);
					const int cell = std::max(16, static_cast<int>(std::ceil(Size() * 2.0f)));
					const int cols = 8;
					const int rows = (count + cols - 1) / cols;
					const int width = cols * cell;
					const int height = rows * cell;
					const int size = cell * kSupersample;

					std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4, 0);
					std::vector<float> coverage(static_cast<size_t>(size) * size);
					const float samples = static_cast<float>(kSupersample * kSupersample);

					for (int i = 0; i < count; ++i)
					{
						std::fill(coverage.begin(), coverage.end(), 0.0f);

						std::vector<Shape> shapes;
						ViewBox view;
						ParseSvg(kIconSvg[i], shapes, view);
						for (const Shape& shape : shapes)
							Rasterize(shape, view, size, coverage);

						const int ox = (i % cols) * cell;
						const int oy = (i / cols) * cell;
						for (int y = 0; y < cell; ++y)
						{
							for (int x = 0; x < cell; ++x)
							{
								float sum = 0.0f;
								for (int sy = 0; sy < kSupersample; ++sy)
									for (int sx = 0; sx < kSupersample; ++sx)
										sum += coverage[static_cast<size_t>(y * kSupersample + sy) * size + x * kSupersample + sx];
								const size_t at = (static_cast<size_t>(oy + y) * width + ox + x) * 4;
								pixels[at] = pixels[at + 1] = pixels[at + 2] = 255;
								pixels[at + 3] = static_cast<unsigned char>(std::lround(std::clamp(sum / samples, 0.0f, 1.0f) * 255.0f));
							}
						}
					}

					g_Atlas.cell = cell;
					g_Atlas.cols = cols;
					g_Atlas.rows = rows;

					auto texture = Texture::Create("EditorIconAtlas");
					texture->SetFilterMode(FilterMode::LINEAR);
					texture->SetWrapMode(WrapMode::CLAMP_TO_EDGE);
					DispatchRHI(texture.get(), [texture, pixels = std::move(pixels), width, height]() mutable {
						texture->CreateEmpty(width, height, 0, TextureFormat::RGBA8, TextureType::TEXTURE_2D, false);
						texture->SetPixels(pixels.data());
						std::lock_guard<std::mutex> lock(g_Atlas.mutex);
						if (g_Atlas.requested)
							g_Atlas.texture = texture;
					});
				}

				// 0 until the upload lands; the icon is then skipped for a frame.
				uintptr_t AtlasTextureId()
				{
					{
						std::lock_guard<std::mutex> lock(g_Atlas.mutex);
						if (g_Atlas.texture != nullptr) return g_Atlas.texture->GetID();
						if (g_Atlas.requested) return 0;
						g_Atlas.requested = true;
					}
					BuildAtlas();
					std::lock_guard<std::mutex> lock(g_Atlas.mutex);
					return g_Atlas.texture != nullptr ? g_Atlas.texture->GetID() : 0;
				}

				std::unordered_map<ImGuiID, EIcon> g_TitleIcons;

				std::map<std::pair<std::string, int>, std::string> g_TitleCache;

				// ImGui's menu-set test is private to imgui_widgets.cpp.
				bool IsRootOfOpenMenuSet()
				{
					ImGuiContext& g = *GImGui;
					ImGuiWindow* window = g.CurrentWindow;
					if ((g.OpenPopupStack.Size <= g.BeginPopupStack.Size) || (window->Flags & ImGuiWindowFlags_ChildMenu))
						return false;
					const ImGuiPopupData* upper_popup = &g.OpenPopupStack[g.BeginPopupStack.Size];
					if (window->DC.NavLayerCurrent != upper_popup->ParentNavLayer)
						return false;
					return upper_popup->Window != nullptr && (upper_popup->Window->Flags & ImGuiWindowFlags_ChildMenu) &&
						ImGui::IsWindowChildOf(upper_popup->Window, window, true, false);
				}

				// Where RenderWindowTitleBarContents starts the title string:
				// past the collapse button, under the style's title alignment.
				float TitleBarTextOriginX(const ImGuiWindow* window)
				{
					ImGuiContext& g = *GImGui;
					const ImGuiStyle& style = g.Style;
					const ImRect title = window->TitleBarRect();
					const float width = title.GetWidth() - window->WindowBorderSize * 2.0f;
					const float button = g.FontSize + style.ItemInnerSpacing.x;
					const bool has_collapse_button = !(window->Flags & ImGuiWindowFlags_NoCollapse) && (style.WindowMenuButtonPosition != ImGuiDir_None);

					float pad_l = style.FramePadding.x;
					float pad_r = style.FramePadding.x;
					if (window->HasCloseButton) pad_r += button;
					if (has_collapse_button && style.WindowMenuButtonPosition == ImGuiDir_Right) pad_r += button;
					if (has_collapse_button && style.WindowMenuButtonPosition == ImGuiDir_Left) pad_l += button;
					if (pad_l > style.FramePadding.x) pad_l += style.ItemInnerSpacing.x;
					if (pad_r > style.FramePadding.x) pad_r += style.ItemInnerSpacing.x;

					const float align = style.WindowTitleAlign.x;
					const float text_w = ImGui::CalcTextSize(window->Name, nullptr, true).x;
					if (align > 0.0f && align < 1.0f)
					{
						const float centerness = ImSaturate(1.0f - ImFabs(align - 0.5f) * 2.0f);
						const float pad_extend = ImMin(ImMax(pad_l, pad_r), width - pad_l - pad_r - text_w);
						pad_l = ImMax(pad_l, pad_extend * centerness);
						pad_r = ImMax(pad_r, pad_extend * centerness);
					}
					return title.Min.x + window->WindowBorderSize + pad_l + (width - pad_l - pad_r - text_w) * align;
				}

				// Mirrors ImGui::ButtonEx with an icon in front of an optional label.
				bool ButtonImpl(EIcon icon, const char* label, bool with_label, bool small, bool active, const char* tooltip,
								float icon_scale = 1.0f, bool square = false)
				{
					ImGuiWindow* window = ImGui::GetCurrentWindow();
					if (window->SkipItems) return false;

					ImGuiContext& g = *GImGui;
					const ImGuiStyle& style = g.Style;
					const ImGuiID id = window->GetID(label);
					const float icon_size = Size() * icon_scale;
					const ImVec2 label_size = with_label ? ImGui::CalcTextSize(label, nullptr, true) : ImVec2(0.0f, 0.0f);
					const float content_w = with_label ? icon_size + kIconGap + label_size.x : icon_size;
					const float content_h = ImMax(icon_size, label_size.y);
					const float padding_y = small ? 0.0f : style.FramePadding.y;
					ImVec2 size(content_w + style.FramePadding.x * 2.0f, content_h + padding_y * 2.0f);
					if (square) size = ImVec2(ImMax(size.x, size.y), ImMax(size.x, size.y));

					const ImVec2 pos = window->DC.CursorPos;
					const ImRect bb(pos, ImVec2(pos.x + size.x, pos.y + size.y));
					ImGui::ItemSize(size, padding_y);
					if (!ImGui::ItemAdd(bb, id)) return false;

					bool hovered, held;
					const bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);

					const ImGuiCol color_idx = active ? ImGuiCol_ButtonActive
						: (held && hovered) ? ImGuiCol_ButtonActive
						: hovered ? ImGuiCol_ButtonHovered
						: ImGuiCol_Button;
					ImGui::RenderNavCursor(bb, id);
					ImGui::RenderFrame(bb.Min, bb.Max, ImGui::GetColorU32(color_idx), true, style.FrameRounding);

					const ImVec2 content(pos.x + style.FramePadding.x, pos.y + (size.y - content_h) * 0.5f);
					Draw(window->DrawList, icon, content, icon_size, Color());
					if (with_label)
					{
						const ImVec2 text_pos(content.x + icon_size + kIconGap, content.y + (content_h - label_size.y) * 0.5f);
						ImGui::RenderTextClipped(text_pos, ImVec2(bb.Max.x - style.FramePadding.x, text_pos.y + label_size.y),
												 label, nullptr, &label_size, ImVec2(0.0f, 0.0f), &bb);
					}

					if (tooltip != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
						ImGui::SetTooltip("%s", tooltip);

					IMGUI_TEST_ENGINE_ITEM_INFO(id, label, g.LastItemData.StatusFlags);
					return pressed;
				}
			}

			float Size()
			{
				return ImGui::GetFontSize() * kIconScale;
			}

			ImU32 Color()
			{
				return ImGui::GetColorU32(GetThemeIconColor());
			}

			void Draw(ImDrawList* draw_list, EIcon icon, ImVec2 pos, float size, ImU32 color)
			{
				const uintptr_t texture_id = AtlasTextureId();
				if (texture_id == 0 || draw_list == nullptr) return;

				const int index = static_cast<int>(icon);
				if (index < 0 || index >= static_cast<int>(EIcon::Count)) return;

				const float atlas_w = static_cast<float>(g_Atlas.cols * g_Atlas.cell);
				const float atlas_h = static_cast<float>(g_Atlas.rows * g_Atlas.cell);
				const float x = static_cast<float>((index % g_Atlas.cols) * g_Atlas.cell);
				const float y = static_cast<float>((index / g_Atlas.cols) * g_Atlas.cell);
				const ImVec2 uv0((x + 0.5f) / atlas_w, (y + 0.5f) / atlas_h);
				const ImVec2 uv1((x + g_Atlas.cell - 0.5f) / atlas_w, (y + g_Atlas.cell - 0.5f) / atlas_h);
				draw_list->AddImage((ImTextureID)(intptr_t)texture_id, pos, ImVec2(pos.x + size, pos.y + size), uv0, uv1, color);
			}

			bool MenuItem(EIcon icon, const char* label, const char* shortcut, bool selected, bool enabled)
			{
				ImGuiWindow* window = ImGui::GetCurrentWindow();
				if (window->SkipItems) return false;

				ImGuiContext& g = *GImGui;
				const ImGuiStyle& style = g.Style;
				const ImVec2 pos = window->DC.CursorPos;
				const char* label_end = ImGui::FindRenderedTextEnd(label);
				const ImVec2 label_size = ImGui::CalcTextSize(label, label_end, false);

				// See ImGui::MenuItemEx() for the hover-check and drag-release handling.
				const bool menuset_is_open = IsRootOfOpenMenuSet();
				if (menuset_is_open)
					ImGui::PushItemFlag(ImGuiItemFlags_NoWindowHoverableCheck, true);

				bool pressed;
				ImGui::PushID(label);
				if (!enabled) ImGui::BeginDisabled();

				const ImGuiSelectableFlags selectable_flags = ImGuiSelectableFlags_SelectOnRelease | ImGuiSelectableFlags_SetNavIdOnHover;
				ImGuiMenuColumns* offsets = &window->DC.MenuColumns;
				const float icon_w = Size();
				const float shortcut_w = (shortcut && shortcut[0]) ? ImGui::CalcTextSize(shortcut, nullptr).x : 0.0f;
				const float checkmark_w = IM_TRUNC(g.FontSize * 1.20f);
				const float min_w = offsets->DeclColumns(icon_w, label_size.x, shortcut_w, checkmark_w);
				const float stretch_w = ImMax(0.0f, ImGui::GetContentRegionAvail().x - min_w);
				const float row_h = ImMax(label_size.y, icon_w);
				const ImVec2 text_pos(pos.x, pos.y + (row_h - label_size.y) * 0.5f);

				pressed = ImGui::Selectable("", false, selectable_flags | ImGuiSelectableFlags_SpanAvailWidth, ImVec2(min_w, row_h));
				if (g.LastItemData.StatusFlags & ImGuiItemStatusFlags_Visible)
				{
					Draw(window->DrawList, icon, ImVec2(pos.x + offsets->OffsetIcon, pos.y), icon_w, Color());
					ImGui::RenderText(ImVec2(text_pos.x + offsets->OffsetLabel, text_pos.y), label, label_end, false);
					if (shortcut_w > 0.0f)
					{
						ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_TextDisabled]);
						ImGui::RenderText(ImVec2(text_pos.x + offsets->OffsetShortcut + stretch_w, text_pos.y), shortcut, nullptr, false);
						ImGui::PopStyleColor();
					}
					if (selected)
						ImGui::RenderCheckMark(window->DrawList,
											   ImVec2(text_pos.x + offsets->OffsetMark + stretch_w + g.FontSize * 0.40f, text_pos.y + g.FontSize * 0.134f * 0.5f),
											   ImGui::GetColorU32(ImGuiCol_Text), g.FontSize * 0.866f);
				}

				const ImGuiID id = g.LastItemData.ID;
				if (g.ActiveId == id && g.HoveredId != id && g.ActiveIdSource == ImGuiInputSource_Mouse && ImGui::IsMouseDragging(0))
				{
					ImGui::ClearActiveID();
					ImGui::SetKeyOwner(ImGuiKey_MouseLeft, ImGuiKeyOwner_NoOwner);
				}

				IMGUI_TEST_ENGINE_ITEM_INFO(g.LastItemData.ID, label, g.LastItemData.StatusFlags | ImGuiItemStatusFlags_Checkable | (selected ? ImGuiItemStatusFlags_Checked : 0));
				if (!enabled) ImGui::EndDisabled();
				ImGui::PopID();
				if (menuset_is_open)
					ImGui::PopItemFlag();
				return pressed;
			}

			bool MenuItem(EIcon icon, const char* label, const char* shortcut, bool* selected, bool enabled)
			{
				if (!MenuItem(icon, label, shortcut, selected ? *selected : false, enabled)) return false;
				if (selected) *selected = !*selected;
				return true;
			}

			bool SmallButton(EIcon icon, const char* label)
			{
				return ButtonImpl(icon, label, true, true, false, nullptr);
			}

			float ButtonWidth(const char* label)
			{
				const ImGuiStyle& style = ImGui::GetStyle();
				return Size() + kIconGap + ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f;
			}

			bool IconButton(EIcon icon, const char* id, const char* tooltip)
			{
				return ButtonImpl(icon, id, false, false, false, tooltip);
			}

			float IconButtonWidth()
			{
				return Size() + ImGui::GetStyle().FramePadding.x * 2.0f;
			}

			bool IconToggleButton(EIcon icon, const char* id, bool active, const char* tooltip)
			{
				return ButtonImpl(icon, id, false, false, active, tooltip);
			}

			bool ToolbarButton(EIcon icon, const char* id, const char* tooltip, bool active)
			{
				return ButtonImpl(icon, id, false, false, active, tooltip, kToolbarIconScale, true);
			}

			float ToolbarButtonHeight()
			{
				const ImGuiStyle& style = ImGui::GetStyle();
				return Size() * kToolbarIconScale + ImMax(style.FramePadding.x, style.FramePadding.y) * 2.0f;
			}

			const char* Title(const char* title, EIcon icon)
			{
				g_TitleIcons[ImHashStr(title)] = icon;

				// The title is laid out by ImGui as plain text, so the icon
				// gets its room from leading spaces.
				const float space = ImGui::CalcTextSize(" ").x;
				const int indent = space > 0.0f ? static_cast<int>(std::ceil(Size() / space)) : 0;
				std::string& cached = g_TitleCache[{title, indent}];
				if (cached.empty())
					cached = std::string(static_cast<size_t>(indent), ' ') + title + "###" + title;
				return cached.c_str();
			}

			void DrawTitles()
			{
				ImGuiContext& g = *GImGui;
				const float size = Size();
				const ImU32 color = Color();

				for (const auto& [id, icon] : g_TitleIcons)
				{
					ImGuiWindow* window = ImGui::FindWindowByID(id);
					if (window == nullptr) continue;

					ImDrawList* draw_list = nullptr;
					ImVec2 pos;
					ImGuiDockNode* node = window->DockNode;
					if (node != nullptr && node->TabBar != nullptr && node->HostWindow != nullptr)
					{
						ImGuiTabBar* tab_bar = node->TabBar;
						ImGuiTabItem* tab = ImGui::TabBarFindTabByID(tab_bar, window->TabId);
						if (tab == nullptr || tab->LastFrameVisible != g.FrameCount || tab->Width <= 1.0f) continue;

						pos.x = tab_bar->BarRect.Min.x + IM_TRUNC(tab->Offset - tab_bar->ScrollingAnim) + tab_bar->FramePadding.x;
						pos.y = tab_bar->BarRect.Min.y + (tab_bar->BarRect.GetHeight() - size) * 0.5f;
						if (pos.x + size < tab_bar->ScrollingRectMinX || pos.x > tab_bar->ScrollingRectMaxX) continue;
						draw_list = node->HostWindow->DrawList;
					}
					else if (window->LastFrameActive == g.FrameCount && window->TitleBarRect().GetHeight() > 0.0f)
					{
						const ImRect title = window->TitleBarRect();
						pos = ImVec2(TitleBarTextOriginX(window), title.Min.y + (title.GetHeight() - size) * 0.5f);
						draw_list = window->DrawList;
					}
					else
					{
						continue;
					}

					Draw(draw_list, icon, pos, size, color);
				}
			}

			void Shutdown()
			{
				std::shared_ptr<Texture> texture;
				{
					std::lock_guard<std::mutex> lock(g_Atlas.mutex);
					texture = std::move(g_Atlas.texture);
					g_Atlas.texture.reset();
					g_Atlas.requested = false;
				}
				// Release on the thread that owns the GPU context.
				if (texture != nullptr)
					DispatchRHI(texture.get(), [texture]() {});
			}
		}
	}
}

#endif // WITH_EDITOR
