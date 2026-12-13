import SwiftUI

struct CustomSegmentedControl<T: Hashable & Identifiable>: View {
    let items: [T]
    @Binding var selection: T
    let titleProvider: (T) -> String

    @Namespace private var pillNamespace

    init(items: [T], selection: Binding<T>, title: @escaping (T) -> String) {
        self.items = items
        self._selection = selection
        self.titleProvider = title
    }

    var body: some View {
        HStack(spacing: 4) {
            ForEach(items) { item in
                let isSelected = (item == selection)
                Button {
                    withAnimation(.spring(response: 0.25, dampingFraction: 0.85)) {
                        selection = item
                    }
                } label: {
                    Text(titleProvider(item))
                        .font(.subheadline.weight(isSelected ? .semibold : .regular))
                        .foregroundStyle(isSelected ? Color.primary : Color.secondary)
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 8)
                        .contentShape(Rectangle())
                        .background {
                            if isSelected {
                                Capsule()
                                    .fill(Color.accentColor.opacity(0.22))
                                    .matchedGeometryEffect(id: "segmentPill", in: pillNamespace)
                            }
                        }
                }
                .buttonStyle(.plain)
            }
        }
        .padding(4)
        .background(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(Color(.secondarySystemBackground))
        )
    }
}
